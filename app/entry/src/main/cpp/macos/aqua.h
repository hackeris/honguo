// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "panel_socket.h"
#include <chrono>
#include <poll.h>

namespace honguo::panel {

// guest/panel/mac-input.c, one command per private Aqua socket. Use the
// panel's UID check here too. Never perform these waits on the UI thread.
class Aqua {
    using Clock = std::chrono::steady_clock;
    int fd;
    Clock::time_point deadline;

    bool transfer(uint8_t *p, size_t size, bool writing)
    {
        while (fd >= 0 && size) {
            auto remaining = deadline - Clock::now();
            if (remaining <= Clock::duration::zero()) return false;
            const ssize_t n = writing ? send(fd, p, size, MSG_NOSIGNAL | MSG_DONTWAIT) :
                                        recv(fd, p, size, MSG_DONTWAIT);
            if (n > 0) {
                p += n;
                size -= n;
                continue;
            }
            if (!n) return false;
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
            const short event = writing ? POLLOUT : POLLIN;
            pollfd item{fd, event, 0};
            const auto ms = std::chrono::ceil<std::chrono::milliseconds>(remaining);
            const int ready = poll(&item, 1, static_cast<int>(ms.count()));
            if (ready < 0 && errno == EINTR) continue;
            if (ready <= 0 || !(item.revents & event)) return false;
        }
        return !size;
    }

public:
    explicit Aqua(const std::string &path, int timeoutMs)
        : fd(connectLocal(path)), deadline(Clock::now() + std::chrono::milliseconds(timeoutMs)) {}
    Aqua(const Aqua &) = delete;
    Aqua &operator=(const Aqua &) = delete;
    ~Aqua() { if (fd >= 0) close(fd); }

    // Height divided by main display height in units of 1/65535.
    // A zero height means hidden. A missing reply must keep direct input.
    int menuHeight()
    {
        uint8_t command = 'M', reply[2];
        if (!transfer(&command, 1, true) || !transfer(reply, sizeof reply, false)) return -1;
        return reply[0] * 256 + reply[1];
    }
};

} // namespace honguo::panel
