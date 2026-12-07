#define _XOPEN_SOURCE 700

#include "napi_darling.h"

#include <errno.h>
#include <stdbool.h>

#ifdef HONGUO_DARLING_SANDBOX
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sandbox/dispatcher.h"
#include "sandbox/guest_external_entry.h"
#include "sandbox/rootfs_setup.h"
#include "sandbox/vfs_normalize.h"
#include "sandbox/vfs_pts.h"

struct boot_work {
    napi_async_work work;
    napi_deferred deferred;
    char files_dir[PATH_MAX];
    char request_id[49];
    struct guest_external_result guest;
    const char *stage;
    int status;
    int cleanup;
    unsigned killed;
    bool trace;
    bool ipc;
};

struct boot_trace {
    FILE *file;
    size_t remaining;
};

static const char trace_limit_message[] = "[trace limit reached]\n";

static atomic_flag boot_in_progress = ATOMIC_FLAG_INIT;

static int make_path(char *out, size_t capacity, const char *dir, const char *name)
{
    int length = snprintf(out, capacity, "%s/%s", dir, name);
    return length >= 0 && (size_t)length < capacity ? 0 : -ENAMETOOLONG;
}

static int remove_entry(const char *path, const struct stat *stat_buffer, int type, struct FTW *context)
{
    (void)stat_buffer;
    (void)type;
    (void)context;
    return remove(path);
}

static int prepare_rootfs(const char *files_dir, const char *rootfs)
{
    struct stat current;
    if (lstat(rootfs, &current) == 0) {
        return S_ISDIR(current.st_mode) ? 0 : -ENOTDIR;
    }
    if (errno != ENOENT) {
        return -errno;
    }

    char archive[PATH_MAX];
    char staging[PATH_MAX];
    int result = make_path(archive, sizeof(archive), files_dir, "darling-rootfs-v1.tar");
    if (result == 0) {
        result = make_path(staging, sizeof(staging), files_dir, ".darling-rootfs.XXXXXX");
    }
    if (result != 0) {
        return result;
    }
    if (lstat(archive, &current) != 0) {
        return -errno;
    }
    if (!S_ISREG(current.st_mode)) {
        return -EINVAL;
    }
    if (mkdtemp(staging) == NULL) {
        return -errno;
    }
    result = rootfs_untar_path(staging, archive);
    if (result == 0 && rename(staging, rootfs) == 0) {
        return 0;
    }
    if (result == 0) {
        result = -errno;
    }
    (void)nftw(staging, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    return result;
}

static int open_trace(const struct boot_work *job, struct boot_trace *trace)
{
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/darling-trace-%s.log", job->files_dir, job->request_id);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        return -ENAMETOOLONG;
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        return -errno;
    }
    trace->file = fdopen(fd, "w");
    if (trace->file == NULL) {
        int error = errno;
        close(fd);
        return -error;
    }
    trace->remaining = 8u * 1024u * 1024u - (sizeof(trace_limit_message) - 1u);
    return 0;
}

static void write_trace(void *context, const char *line)
{
    struct boot_trace *trace = context;
    size_t length = strlen(line) + 1;
    if (trace->remaining == 0) {
        return;
    }
    if (length < trace->remaining) {
        trace->remaining -= length;
        fprintf(trace->file, "%s\n", line);
    } else {
        trace->remaining = 0;
        fputs(trace_limit_message, trace->file);
    }
}

static int run_guest(struct boot_work *job)
{
    job->stage = "sandbox-lease";
    int status = (int)vfs_pts_lease_acquire(job->files_dir);
    if (status != 0) {
        return status;
    }

    job->stage = "rootfs";
    struct sandbox_profile profile = *sandbox_profile_default();
    status = make_path(profile.rootfs_dir, sizeof(profile.rootfs_dir), job->files_dir, "darling-rootfs-v1");
    if (status == 0) {
        status = prepare_rootfs(job->files_dir, profile.rootfs_dir);
    }
    if (status != 0) {
        return status;
    }
    profile.identity_uid = 1000;
    profile.identity_gid = 1000;
    profile.exec_identity = SANDBOX_EXEC_IDENTITY_COLLAB;

    job->stage = "sandbox-profile";
    char error[256] = {0};
    status = vfs_norm_ctx_set_profile(&profile, error, sizeof(error));
    if (status != 0) {
        snprintf(job->guest.out_tail, sizeof(job->guest.out_tail), "%s", error);
        return status;
    }

    static const char argv_prefix[] = "/usr/bin/bash\0/opt/honguo/run-arm64-boot.sh\0/tmp/";
    static const char ipc_arg[] = "ipc";
    static const char environment[] = "PATH=/usr/bin:/bin\0HOME=/home/user\0USER=user\0LOGNAME=user\0"
        "LC_ALL=C\0DSERVER_LOG_STDERR=1";
    char argv[sizeof(argv_prefix) + sizeof(job->request_id) + sizeof(ipc_arg)];
    memcpy(argv, argv_prefix, sizeof(argv_prefix) - 1);
    size_t argv_len = sizeof(argv_prefix) - 1;
    size_t request_size = strlen(job->request_id) + 1;
    memcpy(argv + argv_len, job->request_id, request_size);
    argv_len += request_size;
    if (job->ipc) {
        memcpy(argv + argv_len, ipc_arg, sizeof(ipc_arg));
        argv_len += sizeof(ipc_arg);
    }

    struct boot_trace trace = {0};
    if (job->trace) {
        job->stage = "trace-open";
        status = open_trace(job, &trace);
        if (status != 0) {
            return status;
        }
    }

    const struct guest_external_opts options = {
        .guest_path = "/usr/bin/bash",
        .argv_bytes = argv,
        .argv_len = argv_len,
        .envp_bytes = environment,
        .envp_len = sizeof(environment),
        .timeout_ms = 110000,
        .own_process_group = 1,
        .startup_mmap_diagnostics = 1,
        .out_line = job->trace ? write_trace : NULL,
        .out_ctx = &trace,
    };
    struct guest_external_handle handle;
    job->stage = "guest-start";
    if (job->trace) {
        sandbox_trace_set(1);
    }
    status = guest_external_start(&options, &handle);
    if (job->trace) {
        sandbox_trace_set(0);
    }
    if (status != 0) {
        if (trace.file != NULL) {
            fclose(trace.file);
        }
        if (handle.start_failure_stage != NULL) {
            job->stage = handle.start_failure_stage;
        }
        return status;
    }

    job->stage = job->ipc ? "darling-ipc" : "darling-boot";
    status = guest_external_wait(&options, &handle, &job->guest);
    if (trace.file != NULL) {
        fclose(trace.file);
    }
    job->cleanup = (int)vfs_pts_runtime_quiesce(2000, &job->killed);
    if (status != 0) {
        return status;
    }
    if (job->guest.timed_out) {
        return -ETIMEDOUT;
    }
    if (job->guest.sig != 0) {
        return 128 + job->guest.sig;
    }
    return job->guest.rc != 0 ? job->guest.rc : job->cleanup;
}

static bool get_string(napi_env env, napi_value value, char *out, size_t capacity)
{
    size_t length;
    size_t written;
    return napi_get_value_string_utf8(env, value, NULL, 0, &length) == napi_ok &&
        length > 0 && length < capacity &&
        napi_get_value_string_utf8(env, value, out, capacity, &written) == napi_ok &&
        written == length && strlen(out) == length;
}

static void execute_boot(napi_env env, void *context)
{
    (void)env;
    struct boot_work *job = context;
    if (atomic_flag_test_and_set(&boot_in_progress)) {
        job->stage = "busy";
        job->status = -EBUSY;
        return;
    }
    job->status = run_guest(job);
    atomic_flag_clear(&boot_in_progress);
}

static bool set_text(napi_env env, napi_value object, const char *name, const char *text)
{
    napi_value value;
    return napi_create_string_utf8(env, text, NAPI_AUTO_LENGTH, &value) == napi_ok &&
        napi_set_named_property(env, object, name, value) == napi_ok;
}

static napi_value boot_output(napi_env env, const struct boot_work *job)
{
    napi_value value;
    if (napi_create_object(env, &value) != napi_ok || !set_text(env, value, "stage", job->stage) ||
        !set_text(env, value, "output", job->guest.out_tail)) {
        return NULL;
    }
    const struct {
        const char *name;
        int32_t number;
    } fields[] = {
        {"status", job->status}, {"exitCode", job->guest.rc}, {"signal", job->guest.sig},
        {"cleanup", job->cleanup}, {"killed", (int32_t)job->killed},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        napi_value field;
        if (napi_create_int32(env, fields[i].number, &field) != napi_ok ||
            napi_set_named_property(env, value, fields[i].name, field) != napi_ok) {
            return NULL;
        }
    }
    return value;
}

static void complete_boot(napi_env env, napi_status status, void *context)
{
    struct boot_work *job = context;
    if (status != napi_ok) {
        job->stage = "worker";
        job->status = -ECANCELED;
    }
    napi_value value = boot_output(env, job);
    if (value != NULL) {
        napi_resolve_deferred(env, job->deferred, value);
    } else if (napi_create_string_utf8(env, "Could not create Darling boot result", NAPI_AUTO_LENGTH, &value) == napi_ok) {
        napi_reject_deferred(env, job->deferred, value);
    }
    napi_delete_async_work(env, job->work);
    free(job);
}
#endif

static napi_value boot_available(napi_env env, napi_callback_info info)
{
    (void)info;
    napi_value value;
#ifdef HONGUO_DARLING_SANDBOX
    bool available = true;
#else
    bool available = false;
#endif
    return napi_get_boolean(env, available, &value) == napi_ok ? value : NULL;
}

static napi_value run_probe(napi_env env, napi_callback_info info, bool ipc)
{
#ifdef HONGUO_DARLING_SANDBOX
    struct boot_work *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        napi_throw_error(env, NULL, "Could not allocate Darling boot work");
        return NULL;
    }
    job->ipc = ipc;

    napi_value args[3];
    size_t count = 3;
    if (napi_get_cb_info(env, info, &count, args, NULL, NULL) != napi_ok || count != 3 ||
        !get_string(env, args[0], job->files_dir, sizeof(job->files_dir)) ||
        !get_string(env, args[1], job->request_id, sizeof(job->request_id)) ||
        napi_get_value_bool(env, args[2], &job->trace) != napi_ok ||
        strspn(job->request_id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
            strlen(job->request_id)) {
        free(job);
        napi_throw_type_error(env, NULL, "Expected a files directory, request ID and trace flag");
        return NULL;
    }

    napi_value name;
    napi_value promise;
    if (napi_create_string_utf8(env, "Darling boot", NAPI_AUTO_LENGTH, &name) == napi_ok &&
        napi_create_promise(env, &job->deferred, &promise) == napi_ok &&
        napi_create_async_work(env, NULL, name, execute_boot, complete_boot, job, &job->work) == napi_ok &&
        napi_queue_async_work(env, job->work) == napi_ok) {
        return promise;
    }
    if (job->work != NULL) {
        napi_delete_async_work(env, job->work);
    }
    free(job);
    napi_throw_error(env, NULL, "Could not schedule Darling boot");
#else
    (void)info;
    (void)ipc;
    napi_throw_error(env, NULL, "Darling boot requires a debug HAP with the Sandbox engine");
#endif
    return NULL;
}

static napi_value run_boot(napi_env env, napi_callback_info info)
{
    return run_probe(env, info, false);
}

static napi_value run_ipc(napi_env env, napi_callback_info info)
{
    return run_probe(env, info, true);
}

napi_value register_darling_boot(napi_env env, napi_value exports)
{
    const napi_property_descriptor properties[] = {
        {.utf8name = "isDarlingBootEnabled", .method = boot_available, .attributes = napi_default},
        {.utf8name = "runDarlingBoot", .method = run_boot, .attributes = napi_default},
        {.utf8name = "runDarlingIpc", .method = run_ipc, .attributes = napi_default},
    };
    return napi_define_properties(env, exports, sizeof(properties) / sizeof(properties[0]), properties) == napi_ok
        ? exports : NULL;
}
