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

// Keep IDTM and its first sample in one write. The receiver remembers the
// time until the next IDTM, including zero for an event timed on arrival.
inline bool sendInput(int fd, const Packet *events, size_t count, uint64_t ns, uint64_t &last)
{
    Packet time{tag("IDTM"), uint32_t(ns), uint32_t(ns >> 32), 0, 0};
    iovec parts[] = {{time.data(), sizeof time}, {const_cast<Packet *>(events), count * sizeof(Packet)}};
    msghdr message{};
    const bool stamp = ns != last;
    message.msg_iov = parts + (stamp ? 0 : 1);
    message.msg_iovlen = stamp ? 2 : 1;
    const ssize_t size = (count + (stamp ? 1 : 0)) * sizeof(Packet);
    ssize_t n;
    do n = sendmsg(fd, &message, MSG_NOSIGNAL | MSG_DONTWAIT); while (n < 0 && errno == EINTR);
    if (n != size) return false;
    last = ns;
    return true;
}

inline int connectLocal(const std::string &path)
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
    if (!error) return fd;
    close(fd);
    return -error;
}

inline int connectPanel(const std::string &path)
{
    const int fd = connectLocal(path);
    if (fd < 0) return fd;
    const Packet cursor{tag("IDCU"), 1, kRows, 0, 0};
    const Packet fallbackOnly{tag("IDNP"), 1, 0, 0, 0};
    if (send(fd, fallbackOnly.data(), sizeof fallbackOnly, MSG_NOSIGNAL) == sizeof fallbackOnly &&
        send(fd, cursor.data(), sizeof cursor, MSG_NOSIGNAL) == sizeof cursor) return fd;
    close(fd);
    return -EPIPE;
}

} // namespace honguo::panel
