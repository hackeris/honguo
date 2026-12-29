#include "napi_memory_probe.h"

#include "fixtures/memory_probe.h"

#include <errno.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#if defined(HONGUO_MEMORY_PROBE) || defined(HONGUO_IKERNEL_PROBE)
#include <AbilityKit/native_child_process.h>
#include <poll.h>
#include <sys/socket.h>

static struct memory_probe_result launch_probe(const char *entry, char *fd_name,
    struct memory_probe_result (*receive)(int fd, int32_t pid))
{
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
        return (struct memory_probe_result){.stage = "socketpair", .status = -errno};
    }

    NativeChildProcess_Fd target_socket = {.fdName = fd_name, .fd = sockets[1]};
    NativeChildProcess_Args args = {.fdList = {.head = &target_socket}};
    NativeChildProcess_Options options = {.isolationMode = NCP_ISOLATION_MODE_NORMAL};
    int32_t target_pid = 0;
    const int status = OH_Ability_StartNativeChildProcess(entry, args, options, &target_pid);
    close(sockets[1]);
    struct memory_probe_result result = {.stage = "NativeChildProcess", .status = status};
    if (status == NCP_NO_ERROR && target_pid > 0 && target_pid != (int32_t)getpid()) {
        result = receive(sockets[0], target_pid);
    } else if (status == NCP_NO_ERROR) {
        result.status = -EPROTO;
    }
    close(sockets[0]);
    return result;
}
#endif

static struct memory_probe_result launch_memory_probe(void)
{
#ifdef HONGUO_MEMORY_PROBE
    char fd_name[] = MEMORY_PROBE_FD_NAME;
    return launch_probe("libdarwin_mach_service.so:RunMemoryProbeTarget", fd_name, memory_probe_server);
#else
    return (struct memory_probe_result){.stage = "Sandbox memory probe source", .status = -ENOSYS};
#endif
}

#ifdef HONGUO_IKERNEL_PROBE
#include "ikernel_probe.h"

static struct memory_probe_result receive_host_probe(int fd, int32_t pid)
{
    const char *stages[] = {"pages", "fork-shared-memory", "signal", "seccomp", "guest-trap", "host-syscall", "ok"};
    struct memory_probe_result result = {.stage = "child-handshake", .target_pid = pid};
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
#endif

static struct memory_probe_result launch_host_probe(void)
{
#ifdef HONGUO_IKERNEL_PROBE
    char fd_name[] = IKERNEL_PROBE_FD_NAME;
    return launch_probe("libdarwin_mach_service.so:RunIkernelHostProbe", fd_name, receive_host_probe);
#else
    return (struct memory_probe_result){.stage = "debug-build-required", .status = -ENOSYS};
#endif
}

struct probe_work {
    napi_async_work work;
    napi_deferred deferred;
    struct memory_probe_result result;
    bool ikernel_host;
};

static atomic_flag probe_in_progress = ATOMIC_FLAG_INIT;

static napi_value probe_output(napi_env env, const struct memory_probe_result *result)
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
        job->result = (struct memory_probe_result){.stage = "busy", .status = -EBUSY};
        return;
    }
    job->result = job->ikernel_host ? launch_host_probe() : launch_memory_probe();
    atomic_flag_clear(&probe_in_progress);
}

static void complete_probe(napi_env env, napi_status status, void *context)
{
    struct probe_work *job = context;
    const struct memory_probe_result result = status == napi_ok ? job->result :
        (struct memory_probe_result){.stage = "worker", .status = -ECANCELED};
    napi_value value = probe_output(env, &result);
    if (value != NULL) {
        napi_resolve_deferred(env, job->deferred, value);
    } else if (napi_create_string_utf8(env, "Could not create memory probe result", NAPI_AUTO_LENGTH, &value) == napi_ok) {
        napi_reject_deferred(env, job->deferred, value);
    }
    napi_delete_async_work(env, job->work);
    free(job);
}

static napi_value schedule_probe(napi_env env, bool ikernel_host)
{
    struct probe_work *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        napi_throw_error(env, NULL, "Could not allocate memory probe work");
        return NULL;
    }
    job->ikernel_host = ikernel_host;
    napi_value name;
    napi_value promise;
    const char *work_name = ikernel_host ? "ikernel host probe" : "Darling memory probe";
    if (napi_create_string_utf8(env, work_name, NAPI_AUTO_LENGTH, &name) != napi_ok ||
        napi_create_promise(env, &job->deferred, &promise) != napi_ok ||
        napi_create_async_work(env, NULL, name, execute_probe, complete_probe, job, &job->work) != napi_ok ||
        napi_queue_async_work(env, job->work) != napi_ok) {
        if (job->work != NULL) {
            napi_delete_async_work(env, job->work);
        }
        free(job);
        napi_throw_error(env, NULL, "Could not schedule memory probe");
        return NULL;
    }
    return promise;
}

static napi_value run_probe(napi_env env, napi_callback_info info)
{
    (void)info;
    return schedule_probe(env, false);
}

static napi_value run_ikernel_host_probe(napi_env env, napi_callback_info info)
{
    (void)info;
    return schedule_probe(env, true);
}

static napi_value probe_available(napi_env env, napi_callback_info info)
{
    (void)info;
#ifdef HONGUO_MEMORY_PROBE
    const bool enabled = true;
#else
    const bool enabled = false;
#endif
    napi_value value;
    return napi_get_boolean(env, enabled, &value) == napi_ok ? value : NULL;
}

napi_value register_memory_probe(napi_env env, napi_value exports)
{
    const napi_property_descriptor properties[] = {
        {.utf8name = "runDarlingMemoryProbe", .method = run_probe, .attributes = napi_default},
        {.utf8name = "isDarlingMemoryProbeEnabled", .method = probe_available, .attributes = napi_default},
        {.utf8name = "runIkernelHostProbe", .method = run_ikernel_host_probe, .attributes = napi_default},
    };
    if (napi_define_properties(env, exports, sizeof(properties) / sizeof(properties[0]), properties) != napi_ok) {
        napi_throw_error(env, NULL, "Could not register memory probe");
        return NULL;
    }
    return exports;
}
