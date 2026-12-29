// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/panel_peer.h"

#include <cassert>
#include <cstdio>
#include <sys/wait.h>

using honguo::panelPeer;

static ucred credentials(int fd)
{
    ucred p{};
    socklen_t length = sizeof p;
    assert(!getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &p, &length) && length == sizeof p);
    return p;
}

int main()
{
    int control[2], input[2];
    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, control));
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, input));
    assert(!panelPeer.capture(control[1])); // A self-created pair is not the parent.
    assert(!panelPeer.matches(credentials(input[1])));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(control[0]);
        close(input[0]);
        assert(!panelPeer.capture(input[1]));
        assert(panelPeer.capture(control[1]));
        close(control[1]);
        ucred peer = credentials(input[1]);
        assert(peer.pid == getppid() && panelPeer.matches(peer));
        ucred other = peer;
        other.uid++;
        assert(!panelPeer.matches(other));
        other = peer;
        other.gid++;
        assert(!panelPeer.matches(other));
        int local[2];
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, local));
        assert(!panelPeer.matches(credentials(local[1]))); // Same UID and executable.
        assert(!panelPeer.capture(-1) && !panelPeer.matches(peer));
        _exit(0);
    }
    close(control[1]);
    close(input[1]);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    close(control[0]);
    close(input[0]);
    puts("panel peer: inherited control credentials, wrong transport, self, uid and gid OK");
}
