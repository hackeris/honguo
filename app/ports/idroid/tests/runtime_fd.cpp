// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/runtime_probe.h"
#include <cassert>
#include <cstdio>
#include <fcntl.h>
#include <pthread.h>
#include <sys/wait.h>

using namespace honguo::runtime_fd;

// Simulate two independent runtime clients in a disposable process.
static int writer = -1, closer = -1;

static void nativeChild()
{
    const ssize_t result = write(writer, "native", 6);
    if (result != 6 && !(result < 0 && errno == EBADF)) _exit(2);
    close(closer);
}

static void checkCallbacks()
{
    int ordinary[2];
    assert(!pipe(ordinary));
    assert(!probeCallbacks() && !callbackSlots);
    for (int fd = 7; fd < probeLimit; ++fd) {
        if (fcntl(fd, F_GETFD) >= 0 || errno != EBADF) continue;
        if (writer < 0) writer = fd;
        else if (fd >= writer + 4) { closer = fd; break; }
    }
    assert(writer > 0 && closer > writer);
    assert(!pthread_atfork(nullptr, nullptr, nativeChild));
    rlimit initial{};
    assert(!getrlimit(RLIMIT_NOFILE, &initial));
    const rlimit small = {static_cast<rlim_t>(2 * (closer + 1)), initial.rlim_max};
    assert(!setrlimit(RLIMIT_NOFILE, &small));
    assert(!probeCallbacks());
    assert(!setrlimit(RLIMIT_NOFILE, &initial));
    assert(callbackSlots == (hint(writer) | hint(closer)));
    assert(owns(writer) && owns(closer) && !owns(ordinary[0]) && !owns(ordinary[1]));
    assert(write(writer, "unused", 6) == -1 && errno == EBADF);
    assert(!owns(writer + 64));
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        assert(owns(writer) && !owns(closer));
        beginTransition();
        finishTransition();
        assert(owns(writer) && owns(closer));
        assert(write(ordinary[1], "guest", 5) == 5);
        _exit(0);
    }
    close(ordinary[1]);
    char data[32]{};
    assert(read(ordinary[0], data, sizeof data) == 5 && !memcmp(data, "guest", 5));
    assert(read(ordinary[0], data, sizeof data) == 0);
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    // Unrelated occupied slots must never be replaced or hidden.
    assert(dup2(ordinary[0], writer) == writer && !protectCallbacks() && !owns(writer));
    close(writer);
    close(closer);
    close(ordinary[0]);
}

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
    checkCallbacks();
    puts("OHOS runtime fds: peer, stale slot, first open, stdio replacement and pipe inheritance OK");
}
