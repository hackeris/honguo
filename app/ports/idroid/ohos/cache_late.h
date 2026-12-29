// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "launch_clock.h"
#include <atomic>
#include <cstdint>
#include <unistd.h>

namespace honguo::cache_text {

// A guest can touch much of the cache first when loading its frameworks,
// then when showing a window. Take at most one sample in each interval,
// piggybacking on existing IPC / workqueue calls. No timer or wakeup.
// arm and reset are single-threaded. All workers see immutable deadlines.
class Later {
    std::atomic<unsigned> pending{0};
    pid_t owner = 0;
    uint64_t early = 0;
    uint64_t last = 0;

    bool ready(unsigned stage, uint64_t now) const
    {
        return stage && now >= (stage == 1 ? early : last);
    }

public:
    static constexpr uint64_t delay = 3000000;
    static constexpr uint64_t finalDelay = 18000000;

    void reset() { pending.store(0); }

    void arm(pid_t pid, uint64_t start)
    {
        owner = pid;
        early = start + delay;
        last = start + finalDelay;
        pending.store(1, std::memory_order_release);
    }

    unsigned claim(pid_t pid, uint64_t now)
    {
        auto stage = pending.load(std::memory_order_acquire);
        if (!ready(stage, now)) return 0;
        // A fork inherits the guest mappings, but not the obligation.
        if (pid <= 0 || pid != owner) {
            reset();
            return 0;
        }
        // Skip a missed first pass instead of running two back-to-back.
        const unsigned next = now < last - delay ? 2 : 0;
        return pending.compare_exchange_strong(stage, next) ? stage : 0;
    }

    unsigned due()
    {
        const auto stage = pending.load(std::memory_order_acquire);
        if (!stage) return 0;
        const auto now = monotonicUs();
        return ready(stage, now) ? claim(getpid(), now) : 0;
    }
};
inline Later later;

} // namespace honguo::cache_text
