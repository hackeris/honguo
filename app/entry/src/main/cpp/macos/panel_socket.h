// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "panel_wire.h"
#include <cerrno>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace honguo::panel {

// Drain adjacent cursor and control records without redrawing intermediate
// positions. Stop at a complete picture so a continuous stream cannot starve
// presentation, surface changes or shutdown. The socket is nonblocking.
inline int readPanel(int fd, Decoder &decoder)
{
    const auto first = decoder.frames;
    for (unsigned n = 0; n < 32 && decoder.frames == first; ++n) {
        auto dst = decoder.writable();
        const ssize_t count = recv(fd, dst.data, dst.size, 0);
        if (count < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
            return -errno;
        }
        if (count == 0) return -EPIPE;
        if (!decoder.advance(static_cast<size_t>(count))) return -EPROTO;
    }
    return 0;
}

inline int connectPanel(const std::string &path)
{
    sockaddr_un address{};
    if (path.empty() || path.size() >= sizeof address.sun_path) return -ENAMETOOLONG;
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -errno;
    int error = 0;
    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address)) error = errno;
    ucred peer{};
    socklen_t size = sizeof peer;
    if (!error && (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) ||
                   size != sizeof peer || peer.uid != geteuid())) error = EPERM;
    const Packet cursor{tag("IDCU"), 1, kRows, 0, 0};
    if (!error && send(fd, cursor.data(), sizeof cursor, MSG_NOSIGNAL) != sizeof cursor) error = EPIPE;
    if (!error) return fd;
    close(fd);
    return -error;
}

} // namespace honguo::panel
