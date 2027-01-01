#include "napi_host_probe.h"

#include <errno.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

struct host_probe_result {
    const char *stage;
    int32_t status;
    uint32_t checks;
    int32_t target_pid;
};

#ifdef HONGUO_IKERNEL_PROBE
#include "ikernel_probe.h"
#include <AbilityKit/native_child_process.h>
#include <poll.h>
#include <sys/socket.h>

static struct host_probe_result receive_host_probe(int fd, int32_t pid)
{
    const char *stages[] = {"pages", "fork-shared-memory", "signal", "seccomp", "guest-trap", "host-syscall", "ok"};
    struct host_probe_result result = {.stage = "child-handshake", .target_pid = pid};
    int32_t stage = -1;
    while (stage < IKERNEL_PROBE_DONE) {
        struct pollfd ready = {.fd = fd, .events = POLLIN};
        int polled = poll(&ready, 1, 2000);
        if (polled <= 0) {
            result.status = polled == 0 ? -ETIMEDOUT : -errno;
            return result;
        }
        struct ikernel_probe_report report;
        ssize_t count = recv(fd, &report, sizeof(report), MSG_TRUNC | MSG_DONTWAIT);
        if (count == 0) {
            result.status = -EPIPE;
            return result;
        }
        if (count < 0) {
            result.status = -errno;
            return result;
        }
        if (count != sizeof(report) || report.stage < IKERNEL_PROBE_PAGES ||
            report.stage > IKERNEL_PROBE_DONE || report.error < 0 ||
            report.stage != (report.error ? stage : stage + 1)) {
            result.status = -EPROTO;
            return result;
        }
        stage = report.stage;
        result.stage = stages[stage];
        result.checks = (uint32_t)stage;
        if (report.error != 0) {
            result.status = -report.error;
            return result;
        }
    }
    return result;
}
static struct host_probe_result launch_host_probe(void)
{
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
        return (struct host_probe_result){.stage = "socketpair", .status = -errno};
    }

    char fd_name[] = IKERNEL_PROBE_FD_NAME;
    NativeChildProcess_Fd target_socket = {.fdName = fd_name, .fd = sockets[1]};
    NativeChildProcess_Args args = {.fdList = {.head = &target_socket}};
    NativeChildProcess_Options options = {.isolationMode = NCP_ISOLATION_MODE_NORMAL};
    int32_t target_pid = 0;
    const int status = OH_Ability_StartNativeChildProcess(
        "libhonguo_host_probe.so:RunIkernelHostProbe", args, options, &target_pid);
    close(sockets[1]);
    struct host_probe_result result = {.stage = "NativeChildProcess", .status = status};
    if (status == NCP_NO_ERROR && target_pid > 0 && target_pid != (int32_t)getpid()) {
        result = receive_host_probe(sockets[0], target_pid);
    } else if (status == NCP_NO_ERROR) {
        result.status = -EPROTO;
    }
    close(sockets[0]);
    return result;
}

#else
static struct host_probe_result launch_host_probe(void)
{
    return (struct host_probe_result){.stage = "debug-build-required", .status = -ENOSYS};
}
#endif

struct probe_work {
    napi_async_work work;
    napi_deferred deferred;
    struct host_probe_result result;
};

static atomic_flag probe_in_progress = ATOMIC_FLAG_INIT;

static napi_value probe_output(napi_env env, const struct host_probe_result *result)
{
    napi_value output;
    napi_value stage;
    if (napi_create_object(env, &output) != napi_ok ||
        napi_create_string_utf8(env, result->stage, NAPI_AUTO_LENGTH, &stage) != napi_ok ||
        napi_set_named_property(env, output, "stage", stage) != napi_ok) {
        return NULL;
    }
    const struct {
        const char *name;
        int32_t value;
    } fields[] = {
        {"status", result->status},
        {"checks", (int32_t)result->checks},
        {"serverPid", (int32_t)getpid()},
        {"targetPid", result->target_pid},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        napi_value field;
        if (napi_create_int32(env, fields[i].value, &field) != napi_ok ||
            napi_set_named_property(env, output, fields[i].name, field) != napi_ok) {
            return NULL;
        }
    }
    return output;
}

static void execute_probe(napi_env env, void *context)
{
    (void)env;
    struct probe_work *job = context;
    if (atomic_flag_test_and_set(&probe_in_progress)) {
        job->result = (struct host_probe_result){.stage = "busy", .status = -EBUSY};
        return;
    }
    job->result = launch_host_probe();
    atomic_flag_clear(&probe_in_progress);
}

static void complete_probe(napi_env env, napi_status status, void *context)
{
    struct probe_work *job = context;
    const struct host_probe_result result = status == napi_ok ? job->result :
        (struct host_probe_result){.stage = "worker", .status = -ECANCELED};
    napi_value value = probe_output(env, &result);
    if (value != NULL) {
        napi_resolve_deferred(env, job->deferred, value);
    } else if (napi_create_string_utf8(env, "Could not create host probe result", NAPI_AUTO_LENGTH, &value) == napi_ok) {
        napi_reject_deferred(env, job->deferred, value);
    }
    napi_delete_async_work(env, job->work);
    free(job);
}

static napi_value run_ikernel_host_probe(napi_env env, napi_callback_info info)
{
    (void)info;
    struct probe_work *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        napi_throw_error(env, NULL, "Could not allocate host probe work");
        return NULL;
    }
    napi_value name;
    napi_value promise;
    if (napi_create_string_utf8(env, "ikernel host probe", NAPI_AUTO_LENGTH, &name) != napi_ok ||
        napi_create_promise(env, &job->deferred, &promise) != napi_ok ||
        napi_create_async_work(env, NULL, name, execute_probe, complete_probe, job, &job->work) != napi_ok ||
        napi_queue_async_work(env, job->work) != napi_ok) {
        if (job->work != NULL) {
            napi_delete_async_work(env, job->work);
        }
        free(job);
        napi_throw_error(env, NULL, "Could not schedule host probe");
        return NULL;
    }
    return promise;
}

napi_value register_host_probe(napi_env env, napi_value exports)
{
    const napi_property_descriptor properties[] = {
        {.utf8name = "runIkernelHostProbe", .method = run_ikernel_host_probe, .attributes = napi_default},
    };
    if (napi_define_properties(env, exports, sizeof(properties) / sizeof(properties[0]), properties) != napi_ok) {
        napi_throw_error(env, NULL, "Could not register host probe");
        return NULL;
    }
    return exports;
}
