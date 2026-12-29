// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "panel_wire.h"
#include <cerrno>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace honguo::panel {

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
    const Packet cursor{tag("IDCU"), 1, 0, 0, 0};
    if (!error && send(fd, cursor.data(), sizeof cursor, MSG_NOSIGNAL) != sizeof cursor) error = EPIPE;
    if (!error) return fd;
    close(fd);
    return -error;
}

} // namespace honguo::panel
