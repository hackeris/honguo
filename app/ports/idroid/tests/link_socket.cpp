// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include "ohos/link_socket.cpp"

static int peer;

// Simulate inheritance from the listener, including when the client has not
// sent its first packet by the time the worker starts.
extern "C" int __real_accept4(int mode, sockaddr *, socklen_t *, int flags)
{
    if (mode < 0) {
        errno = EAGAIN;
        return -1;
    }
    int sockets[2];
    assert(!socketpair(AF_UNIX, mode | (flags & SOCK_CLOEXEC), 0, sockets));
    peer = sockets[1];
    return sockets[0];
}

int main()
{
    assert(__wrap_accept4(-1, nullptr, nullptr, 0) < 0 && errno == EAGAIN);
    for (int protocol : {SOCK_STREAM, SOCK_SEQPACKET}) {
        for (int inherited : {0, int(SOCK_NONBLOCK)}) {
            for (int wanted : {0, int(SOCK_NONBLOCK)}) {
                int fd = __wrap_accept4(protocol | inherited, nullptr, nullptr, SOCK_CLOEXEC | wanted);
                assert(fd >= 0);
                int state = fcntl(fd, F_GETFL);
                assert(state >= 0 && bool(state & O_NONBLOCK) == bool(wanted));
                assert(fcntl(fd, F_GETFD) & FD_CLOEXEC);
                for (char msg : {'a', 'b'}) {
                    char buf;
                    assert(recv(fd, &buf, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
                    assert(send(peer, &msg, 1, 0) == 1);
                    assert(recv(fd, &buf, 1, 0) == 1 && buf == msg);
                }
                close(fd);
                close(peer);
            }
        }
    }
    puts("link sockets: accept modes, close-on-exec and two messages OK");
}
