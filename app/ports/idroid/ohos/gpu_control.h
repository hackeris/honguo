// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdint>
#include <poll.h>
#include <sys/socket.h>

namespace honguo::gpu {

// A private SOCK_SEQPACKET opened for this session only. The first packet
// starts the driver. Once ready, only a request for queue counters is valid.
inline constexpr uint32_t kCounters = 0x51475048;

enum class Completion { Pending, Reported, Closed, Invalid };

// After gpu-ready the only host-to-owner packet is the host's final
// report. Peeking for EOF without consuming that packet hides the close
// indefinitely. Zero-length packets cannot be valid reports.
template<typename Report>
inline Completion readCompletion(int fd, Report &report)
{
    ssize_t n;
    do n = recv(fd, &report, sizeof report, MSG_TRUNC | MSG_DONTWAIT);
    while (n < 0 && errno == EINTR);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return Completion::Pending;
    if (!n) return Completion::Closed;
    return n == sizeof report ? Completion::Reported : Completion::Invalid;
}

inline bool requestCounters(int fd)
{
    ssize_t n;
    do n = send(fd, &kCounters, sizeof kCounters, MSG_DONTWAIT | MSG_NOSIGNAL);
    while (n < 0 && errno == EINTR);
    return n == sizeof kCounters;
}

inline bool takeRequest(pollfd &owner)
{
    if (owner.revents & (POLLHUP | POLLERR | POLLNVAL)) {
        // The independent owner monitor is responsible for quiescing the GPU.
        owner.fd = -1;
        return false;
    }
    if (!(owner.revents & POLLIN)) return false;
    uint32_t command = 0;
    ssize_t n;
    do n = recv(owner.fd, &command, sizeof command, MSG_TRUNC | MSG_DONTWAIT);
    while (n < 0 && errno == EINTR);
    return n == sizeof command && command == kCounters;
}

} // namespace honguo::gpu
