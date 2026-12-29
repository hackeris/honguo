// SPDX-License-Identifier: GPL-3.0-or-later
// iDroid polls a nonblocking listener and consumes each connection on a worker
// which expects blocking I/O. Some OHOS Unix sockets inherit O_NONBLOCK even
// though accept4 requested only SOCK_CLOEXEC. Restore the requested mode before
// handing the descriptor to a thread. Guest BSD accept() has its own semantics.
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

extern "C" int __real_accept4(int, sockaddr *, socklen_t *, int);
extern "C" int __wrap_accept4(int listener, sockaddr *address, socklen_t *length, int flags)
{
    int fd = __real_accept4(listener, address, length, flags);
    if (fd < 0) return fd;
    int current = fcntl(fd, F_GETFL);
    if (current >= 0) {
        int requested = flags & SOCK_NONBLOCK ? current | O_NONBLOCK : current & ~O_NONBLOCK;
        if (current == requested || fcntl(fd, F_SETFL, requested) == 0) return fd;
    }
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}
