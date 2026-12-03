#include "fixture_mach.h"
#include "fixture_mach_protocol.h"

#include <AbilityKit/native_child_process.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

enum {
    DARWIN_MACH_MSG_TRAP = -31,
    DARWIN_MACH_SEND_RECEIVE = 3,
    DARWIN_MACH_SEND_INVALID_DATA = 0x10000002,
    DARWIN_MACH_SEND_INVALID_DEST = 0x10000003,
    DARWIN_MACH_RCV_TIMED_OUT = 0x10004003,
    DARWIN_MACH_RCV_PORT_DIED = 0x10004009,
};

struct mach_capture {
    int socket_fd;
    int32_t child_pid;
    struct fixture_mach_message *buffer;
};

static _Thread_local struct mach_capture *active_mach;

static int32_t dispatch_mach_msg(struct fixture_mach_message *message, uint32_t options,
    uint32_t send_size, uint32_t receive_size, uint32_t receive_name, uint32_t timeout,
    uint32_t notify, int64_t trap)
{
    const struct mach_capture *capture = active_mach;
    if (capture == NULL || message != capture->buffer || trap != DARWIN_MACH_MSG_TRAP ||
        options != DARWIN_MACH_SEND_RECEIVE || send_size != sizeof(*message) ||
        receive_size < sizeof(*message) || receive_name != MACH_FIXTURE_REPLY_PORT ||
        timeout != 0 || notify != 0) {
        return DARWIN_MACH_SEND_INVALID_DATA;
    }
    if (message->remote_port != MACH_FIXTURE_SERVICE_PORT) {
        return DARWIN_MACH_SEND_INVALID_DEST;
    }
    if (!fixture_mach_request_valid(message)) {
        return DARWIN_MACH_SEND_INVALID_DATA;
    }
    if (send(capture->socket_fd, message, sizeof(*message),
        MSG_DONTWAIT | MSG_NOSIGNAL) != (ssize_t)sizeof(*message)) {
        return DARWIN_MACH_SEND_INVALID_DEST;
    }

    struct pollfd ready = {.fd = capture->socket_fd, .events = POLLIN};
    if (poll(&ready, 1, MACH_FIXTURE_TIMEOUT_MS) <= 0) {
        return DARWIN_MACH_RCV_TIMED_OUT;
    }
    struct fixture_mach_reply reply;
    if (recv(capture->socket_fd, &reply, sizeof(reply), MSG_DONTWAIT | MSG_TRUNC) != (ssize_t)sizeof(reply) ||
        reply.server_pid != capture->child_pid || !fixture_mach_reply_valid(&reply.message)) {
        return DARWIN_MACH_RCV_PORT_DIED;
    }
    *message = reply.message;
    return 0;
}

bool fixture_mach_patch(const struct fixture_exports *library, void *message_slot)
{
    return fixture_patch_trap(library, "_honguo_mach_trap", "_honguo_mach_trampoline",
        message_slot, (uintptr_t)&dispatch_mach_msg);
}

struct fixture_mach_result fixture_mach_call(uintptr_t entry)
{
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
        return (struct fixture_mach_result){.stage = "Mach socketpair", .error_number = errno};
    }

    char fd_name[] = "machFixture";
    NativeChildProcess_Fd child_fd = {.fdName = fd_name, .fd = sockets[1]};
    NativeChildProcess_Args args = {.fdList = {.head = &child_fd}};
    NativeChildProcess_Options options = {.isolationMode = NCP_ISOLATION_MODE_NORMAL};
    const int32_t parent_pid = (int32_t)getpid();
    int32_t child_pid = 0;
    const int error = OH_Ability_StartNativeChildProcess("libdarwin_mach_service.so:RunMachFixtureService",
        args, options, &child_pid);
    close(sockets[1]);
    if (error != NCP_NO_ERROR || child_pid <= 0 || child_pid == parent_pid) {
        close(sockets[0]);
        return (struct fixture_mach_result){.stage = "NativeChildProcess", .error_number = error};
    }

    struct fixture_mach_message message = {
        .bits = MACH_FIXTURE_REQUEST_BITS,
        .size = sizeof(message),
        .local_port = MACH_FIXTURE_REPLY_PORT,
        .id = MACH_FIXTURE_REQUEST_ID,
        .value = 41,
    };
    struct mach_capture capture = {sockets[0], child_pid, &message};
    struct mach_capture *previous = active_mach;
    active_mach = &capture;
    typedef int32_t (*mach_entry)(struct fixture_mach_message *, uint32_t);
    const mach_entry call_guest = (mach_entry)entry;
    const int32_t invalid = call_guest(&message, MACH_FIXTURE_REPLY_PORT);
    message.remote_port = MACH_FIXTURE_SERVICE_PORT;
    const int32_t result = call_guest(&message, MACH_FIXTURE_REPLY_PORT);
    active_mach = previous;

    struct pollfd ready = {.fd = sockets[0], .events = POLLIN};
    uint8_t extra_byte;
    const bool peer_closed = result == 0 && poll(&ready, 1, MACH_FIXTURE_TIMEOUT_MS) > 0 &&
        recv(sockets[0], &extra_byte, sizeof(extra_byte), MSG_DONTWAIT) == 0;
    close(sockets[0]);

    const char *stage = "ok";
    if (invalid != DARWIN_MACH_SEND_INVALID_DEST) {
        stage = "Mach 无效目的端口校验";
    } else if (result != 0 || message.value != 42) {
        stage = "Mach 请求回包";
    } else if (!peer_closed) {
        stage = "Mach 服务连接回收";
    }
    return (struct fixture_mach_result){
        .stage = stage,
        .error_number = invalid != DARWIN_MACH_SEND_INVALID_DEST ? invalid : result,
        .parent_pid = parent_pid,
        .child_pid = child_pid,
        .value = message.value,
    };
}
