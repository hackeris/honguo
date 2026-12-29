#include "bridges/mach_protocol.h"
#ifdef HONGUO_IKERNEL_PROBE
#include "ikernel_probe.h"
#endif
#ifdef HONGUO_MEMORY_PROBE
#include "fixtures/memory_probe.h"
#endif

#include <AbilityKit/native_child_process.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef HONGUO_IKERNEL_PROBE
void RunIkernelHostProbe(NativeChildProcess_Args args)
{
    const NativeChildProcess_Fd *fd = args.fdList.head;
    if (fd == NULL || fd->fdName == NULL || strcmp(fd->fdName, IKERNEL_PROBE_FD_NAME) != 0 || fd->fd < 0) {
        return;
    }
    ikernel_probe_run(fd->fd);
    close(fd->fd);
}
#endif

void RunMachFixtureService(NativeChildProcess_Args args)
{
    const NativeChildProcess_Fd *fd = args.fdList.head;
    if (fd == NULL || fd->fdName == NULL || strcmp(fd->fdName, "machFixture") != 0 || fd->fd < 0) {
        return;
    }
    const int socket_fd = fd->fd;
    struct pollfd ready = {.fd = socket_fd, .events = POLLIN};
    struct fixture_mach_message request;
    if (poll(&ready, 1, MACH_FIXTURE_TIMEOUT_MS) > 0 && (ready.revents & POLLIN) != 0 &&
        recv(socket_fd, &request, sizeof(request), MSG_DONTWAIT | MSG_TRUNC) == (ssize_t)sizeof(request) &&
        fixture_mach_request_valid(&request)) {
        const struct fixture_mach_reply reply = {
            .message = {
                .bits = MACH_FIXTURE_REPLY_BITS,
                .size = sizeof(reply.message),
                .local_port = request.local_port,
                .id = MACH_FIXTURE_REPLY_ID,
                .value = request.value + 1,
            },
            .server_pid = (int32_t)getpid(),
        };
        (void)send(socket_fd, &reply, sizeof(reply), MSG_DONTWAIT | MSG_NOSIGNAL);
    }
    close(socket_fd);
}

#ifdef HONGUO_MEMORY_PROBE
void RunMemoryProbeTarget(NativeChildProcess_Args args)
{
    const NativeChildProcess_Fd *fd = args.fdList.head;
    if (fd == NULL || fd->fdName == NULL || strcmp(fd->fdName, MEMORY_PROBE_FD_NAME) != 0 || fd->fd < 0) {
        return;
    }
    (void)memory_probe_target(fd->fd);
    close(fd->fd);
}
#endif
