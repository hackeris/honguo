// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdint>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

namespace honguo::panel {

// One reader. The surface revision and stop flag carry the state. A single
// pending wake suffices even if the UI changes it again before the next poll.
class PanelWake {
    const int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);

public:
    PanelWake() = default;
    PanelWake(const PanelWake &) = delete;
    PanelWake &operator=(const PanelWake &) = delete;
    ~PanelWake() { if (fd >= 0) close(fd); }

    bool available() const { return fd >= 0; }

    void notify() const
    {
        if (fd < 0) return;
        const uint64_t one = 1;
        // EAGAIN means a wake is already pending.
        while (write(fd, &one, sizeof one) < 0 && errno == EINTR) {}
    }

    enum class Event { Input, Change, Timeout, Closed, Auxiliary };

    Event wait(int socket, int timeout = -1, int auxiliary = -1) const
    {
        // Keep a bounded fallback if the session could not allocate eventfd.
        if (fd < 0 && timeout < 0) timeout = 48;
        pollfd fds[] = {{socket, POLLIN, 0}, {fd, POLLIN, 0}, {auxiliary, POLLIN, 0}};
        const int ready = poll(fds, auxiliary < 0 ? 2 : 3, timeout);
        if (ready < 0) return errno == EINTR ? Event::Change : Event::Closed;
        if (!ready) return Event::Timeout;
        if (fds[1].revents & POLLIN) {
            uint64_t count;
            while (read(fd, &count, sizeof count) < 0 && errno == EINTR) {}
        }
        // Read volume changes before the next batch of audio samples.
        if (fds[2].revents) return Event::Auxiliary;
        // Drain input even if a surface change or peer close arrived with it.
        if (fds[0].revents & POLLIN) return Event::Input;
        if (fds[0].revents || !(fds[1].revents & POLLIN)) return Event::Closed;
        return Event::Change;
    }
};

} // namespace honguo::panel
