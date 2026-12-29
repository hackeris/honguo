// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <sys/socket.h>
#include <unistd.h>

namespace honguo {

// NativeChildProcess and the UI can have the same appspawn executable.
// Identify this desktop's UI by the kernel credentials of the private
// control socketpair that it created, never by a PID in the request.
// Initialized before entering ikernel, inherited read-only by its children.
class PanelPeer {
    ucred owner{};

public:
    bool capture(int control)
    {
        owner = {};
        int kind = 0;
        socklen_t size = sizeof kind;
        if (getsockopt(control, SOL_SOCKET, SO_TYPE, &kind, &size) || size != sizeof kind ||
            kind != SOCK_SEQPACKET) return false;
        ucred peer{};
        size = sizeof peer;
        if (getsockopt(control, SOL_SOCKET, SO_PEERCRED, &peer, &size) || size != sizeof peer ||
            peer.pid <= 0 || peer.pid == getpid() || peer.uid != geteuid()) return false;
        owner = peer;
        return true;
    }

    bool matches(const ucred &peer) const
    {
        return owner.pid > 0 && peer.pid == owner.pid && peer.uid == owner.uid && peer.gid == owner.gid;
    }
};

inline PanelPeer panelPeer;

} // namespace honguo
