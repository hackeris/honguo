// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <poll.h>
#include <sys/socket.h>

namespace honguo::gpu {

// A private SOCK_SEQPACKET opened for this session only. The first packet
// starts the driver. The remaining packets report visibility or ask for counters.
enum class Control : uint32_t {
    None = 0,
    Counters = 0x51475048,
    PanelVisible = 0x56504748,
    PanelHidden = 0x48504748,
};

enum class Completion { Pending, Reported, Closed, Invalid };

// Match iDroid's display recovery policy: try immediately, then surface a
// recurrence inside the next three minutes instead of starting a boot loop.
class DisplayRecovery {
public:
    bool restart(std::chrono::steady_clock::time_point now)
    {
        if (now < retryAt_) return false;
        retryAt_ = now + std::chrono::minutes(3);
        return true;
    }

private:
    std::chrono::steady_clock::time_point retryAt_ = std::chrono::steady_clock::time_point::min();
};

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

inline bool request(int fd, Control command)
{
    ssize_t n;
    do n = send(fd, &command, sizeof command, MSG_DONTWAIT | MSG_NOSIGNAL);
    while (n < 0 && errno == EINTR);
    return n == sizeof command;
}

inline Control takeRequest(pollfd &owner)
{
    if (owner.revents & (POLLHUP | POLLERR | POLLNVAL)) {
        // The independent owner monitor is responsible for quiescing the GPU.
        owner.fd = -1;
        return Control::None;
    }
    if (!(owner.revents & POLLIN)) return Control::None;
    Control command = Control::None;
    ssize_t n;
    do n = recv(owner.fd, &command, sizeof command, MSG_TRUNC | MSG_DONTWAIT);
    while (n < 0 && errno == EINTR);
    if (n == sizeof command &&
        (command == Control::Counters || command == Control::PanelVisible || command == Control::PanelHidden))
        return command;
    return Control::None;
}

} // namespace honguo::gpu
