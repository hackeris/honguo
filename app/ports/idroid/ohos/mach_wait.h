// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "launch_clock.h"
#include <cstdint>
#include <unistd.h>

namespace honguo {

// One scalar IPC call. A vector with a separate receive buffer goes
// through the kernel as two calls. Never attribute an incoming message
// to the task that held the destination at send time. Rights can move.
// Collect only scalar metadata under the IPC lock. Report after unlock.
struct MachWait {
    using Time = unsigned long long;
    Time start, receiveStart = 0;
    int destination = -1;
    int source = -1;
    uint32_t message = 0;

    explicit MachWait(bool enabled) : start(enabled ? monotonicUs() : 0) {}
    void receiving() { if (start) receiveStart = monotonicUs(); }

    // Receive-only calls can include ordinary run-loop idle time.
    // A duration alone says nothing about a hung UI or a slow server.
    template<typename Args, typename Write>
    void finish(const Args &a, uint64_t result, Write write) const
    {
        if (!start) return;
        const auto end = monotonicUs();
        if (end < start || end - start < 20000) return;
        const bool sent = a.options & 1;
        const auto receive = receiveStart && end >= receiveStart ? end - receiveStart : 0;
        write("host-msg us=%llu host=%d tid=%d op=%u sent=%u to=%d sendUs=%llu "
              "from=%d received=%u recvUs=%llu result=%llu",
              start, getpid(), gettid(), unsigned(a.options & 3), sent ? a.id : 0, destination,
              sent ? end - start - receive : 0, source, message, receive, static_cast<Time>(result));
    }
};

} // namespace honguo
