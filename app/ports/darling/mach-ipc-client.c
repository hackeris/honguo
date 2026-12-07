#include "mach-ipc.h"

#include <errno.h>
#include <launch.h>
#include <servers/bootstrap.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool insert_data(launch_data_t dict, const char *key, launch_data_t value)
{
    if (value == NULL) {
        return false;
    }
    if (dict != NULL && launch_data_dict_insert(dict, value, key)) {
        return true;
    }
    launch_data_free(value);
    return false;
}

static bool job_command(const char *command, launch_data_t value)
{
    launch_data_t message = launch_data_alloc(LAUNCH_DATA_DICTIONARY);
    bool inserted = insert_data(message, command, value);
    launch_data_t reply = inserted ? launch_msg(message) : NULL;
    int error = inserted ? errno : ENOMEM;
    if (message != NULL) {
        launch_data_free(message);
    }
    if (reply == NULL) {
        fprintf(stderr, "launchd %s: %s\n", command, strerror(error != 0 ? error : EIO));
        return false;
    }
    error = launch_data_get_type(reply) == LAUNCH_DATA_ERRNO ? launch_data_get_errno(reply) : EPROTO;
    launch_data_free(reply);
    if (error != 0) {
        fprintf(stderr, "launchd %s: %s\n", command, strerror(error));
        return false;
    }
    return true;
}

static bool submit_job(const char *server, const char *server_log)
{
    launch_data_t job = launch_data_alloc(LAUNCH_DATA_DICTIONARY);
    launch_data_t services = launch_data_alloc(LAUNCH_DATA_DICTIONARY);
    if (!insert_data(services, IPC_SERVICE, launch_data_new_bool(true))) {
        if (services != NULL) {
            launch_data_free(services);
        }
        services = NULL;
    }
    if (!insert_data(job, LAUNCH_JOBKEY_MACHSERVICES, services) ||
        !insert_data(job, LAUNCH_JOBKEY_LABEL, launch_data_new_string(IPC_SERVICE)) ||
        !insert_data(job, LAUNCH_JOBKEY_PROGRAM, launch_data_new_string(server)) ||
        !insert_data(job, LAUNCH_JOBKEY_STANDARDERRORPATH, launch_data_new_string(server_log))) {
        if (job != NULL) {
            launch_data_free(job);
        }
        fprintf(stderr, "cannot allocate launchd job\n");
        return false;
    }
    return job_command(LAUNCH_KEY_SUBMITJOB, job);
}

static pid_t roundtrip(const char *phase)
{
    mach_port_t service = MACH_PORT_NULL;
    kern_return_t status = bootstrap_look_up(bootstrap_port, IPC_SERVICE, &service);
    if (status != KERN_SUCCESS) {
        fprintf(stderr, "bootstrap_look_up (%s): %d\n", phase, status);
        return -1;
    }

    mach_port_t reply;
    status = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply);
    if (status != KERN_SUCCESS) {
        fprintf(stderr, "mach_port_allocate: %d\n", status);
        mach_port_deallocate(mach_task_self(), service);
        return -1;
    }
    struct ipc_receive buffer = {
        .message = {
            .header = {
                .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE),
                .msgh_size = sizeof(struct ipc_message),
                .msgh_remote_port = service,
                .msgh_local_port = reply,
                .msgh_id = IPC_REQUEST_ID,
            },
            .value = 41,
        },
    };
    status = mach_msg(&buffer.message.header,
        MACH_SEND_MSG | MACH_SEND_TIMEOUT | MACH_RCV_MSG | MACH_RCV_TIMEOUT,
        sizeof(buffer.message), sizeof(buffer), reply, IPC_TIMEOUT_MS, MACH_PORT_NULL);
    mach_port_destroy(mach_task_self(), reply);
    mach_port_deallocate(mach_task_self(), service);
    if (status != MACH_MSG_SUCCESS) {
        fprintf(stderr, "mach_msg request: %#x\n", status);
        return -1;
    }
    if (buffer.message.header.msgh_id != IPC_REPLY_ID ||
        buffer.message.header.msgh_size != sizeof(buffer.message) ||
        buffer.message.value != 42 || buffer.message.server_pid <= 0 ||
        buffer.message.server_pid == getpid()) {
        fprintf(stderr, "invalid Mach reply: id=%d size=%u value=%d pid=%d\n",
            buffer.message.header.msgh_id, buffer.message.header.msgh_size,
            buffer.message.value, buffer.message.server_pid);
        return -1;
    }
    printf("%s client=%d server=%d request=41 reply=42\n", phase, getpid(), buffer.message.server_pid);
    return buffer.message.server_pid;
}

static bool wait_service_absent(void)
{
    // launchd acknowledges removal before it has reaped the running job.
    for (unsigned retry = 0; retry < 30; ++retry) {
        mach_port_t service = MACH_PORT_NULL;
        kern_return_t status = bootstrap_look_up(bootstrap_port, IPC_SERVICE, &service);
        if (status == BOOTSTRAP_UNKNOWN_SERVICE) {
            puts("lookup=BOOTSTRAP_UNKNOWN_SERVICE");
            return true;
        }
        if (status != KERN_SUCCESS) {
            fprintf(stderr, "bootstrap_look_up after removal: %d\n", status);
            return false;
        }
        mach_port_deallocate(mach_task_self(), service);
        usleep(100000);
    }
    fprintf(stderr, "launchd still advertises the service after removal\n");
    return false;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: mach-ipc-client <server-path> <server-log>\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!submit_job(argv[1], argv[2])) {
        return 1;
    }
    pid_t first = roundtrip("first");
    if (!job_command(LAUNCH_KEY_REMOVEJOB, launch_data_new_string(IPC_SERVICE)) ||
        first < 0 || !wait_service_absent() || !submit_job(argv[1], argv[2])) {
        return 1;
    }
    pid_t second = roundtrip("restart");
    if (!job_command(LAUNCH_KEY_REMOVEJOB, launch_data_new_string(IPC_SERVICE)) || second < 0) {
        return 1;
    }
    if (first == second) {
        fprintf(stderr, "server PID %d was reused\n", first);
        return 1;
    }
    puts("mach-ipc-roundtrip=pass");
    return 0;
}
