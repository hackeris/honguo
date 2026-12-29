// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/runtime_fd.h"
#include <cassert>
#include <cstdio>
#include <fcntl.h>
#include <sys/wait.h>

using namespace honguo::runtime_fd;

int main()
{
    sockaddr_un peer{};
    peer.sun_family = AF_UNIX;
    memcpy(peer.sun_path, destination, sizeof destination);
    constexpr auto length = offsetof(sockaddr_un, sun_path) + sizeof destination;
    assert(matches(peer, length));
    assert(matches(peer, length - 1));
    assert(!matches(peer, length - 2));
    assert(!matches(peer, sizeof(peer) + 1));
    peer.sun_family = AF_INET;
    assert(!matches(peer, length));
    peer.sun_family = AF_UNIX;
    peer.sun_path[sizeof destination - 1] = 'X';
    assert(!matches(peer, length + 1));
    peer.sun_path[0] = 0;
    assert(!matches(peer, length));

    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, pair));
    errno = EINPROGRESS;
    assert(!remember(pair[0]) && errno == EINPROGRESS);
    candidates.store(hint(pair[0])); // simulate a connection at a recycled slot
    assert(!owns(pair[0]) && !owns(pair[1]) && !owns(-1));
    int pipefd[2];
    assert(!pipe(pipefd));
    assert(dup2(pipefd[1], pair[0]) == pair[0]);
    assert(!owns(pair[0]));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        discover();
        assert(!owns(pair[0]));
        close(2);
        errno = EINPROGRESS;
        beginTransition();
        assert(errno == EINPROGRESS && temporary == 4);
        assert((fcntl(2, F_GETFL) & O_PATH) && fcntl(2, F_GETFD) == FD_CLOEXEC);
        // Opening a native socket during startup cannot claim stderr.
        int native[2];
        assert(!socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, native));
        assert(native[0] > 2 && native[1] > 2);
        errno = EINPROGRESS;
        finishTransition();
        assert(errno == EINPROGRESS && temporary == 0);
        assert(fcntl(2, F_GETFD) < 0 && errno == EBADF);
        int replaced = dup(pair[0]);
        assert(replaced == 2);
        beginTransition();
        assert(!temporary);
        close(0);
        close(1);
        beginTransition();
        assert(temporary == 3);
        assert(dup2(pair[0], 1) == 1);
        finishTransition();
        finishTransition();
        assert(fcntl(0, F_GETFD) < 0 && errno == EBADF);
        assert(fcntl(1, F_GETFD) == 0 && fcntl(2, F_GETFD) == 0);
        assert(write(pair[0], "abcdefgh", 8) == 8);
        _exit(0);
    }
    close(pipefd[1]);
    close(pair[0]);
    close(pair[1]);
    char reply[8];
    assert(read(pipefd[0], reply, sizeof reply) == sizeof reply);
    assert(!memcmp(reply, "abcdefgh", 8));
    close(pipefd[0]);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    puts("OHOS runtime fds: peer, stale slot, first open, stdio replacement and pipe inheritance OK");
}
