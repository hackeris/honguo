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
    std::atomic<uint64_t> nextPeriodic{0};

    bool ready(unsigned stage, uint64_t now) const
    {
        if (!stage) return false;
        if (stage == 1) return now >= early;
        if (stage == 2) return now >= last;
        return now >= nextPeriodic.load(std::memory_order_relaxed);
    }

public:
    static constexpr uint64_t delay = 3000000;
    static constexpr uint64_t finalDelay = 18000000;
    static constexpr uint64_t periodicDelay = 60000000;

    void reset()
    {
        pending.store(0);
        nextPeriodic.store(0, std::memory_order_relaxed);
    }

    void arm(pid_t pid, uint64_t start)
    {
        owner = pid;
        early = start + delay;
        last = start + finalDelay;
        nextPeriodic.store(last + periodicDelay, std::memory_order_relaxed);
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
        if (stage < 3) {
            // Skip a missed first pass instead of running two back-to-back.
            const unsigned next = (stage == 1 && now < last - delay) ? 2 : 3;
            if (next == 3)
                nextPeriodic.store(now + periodicDelay, std::memory_order_release);
            return pending.compare_exchange_strong(stage, next) ? stage : 0;
        }
        uint64_t deadline = nextPeriodic.load(std::memory_order_acquire);
        if (now < deadline) return 0;
        return nextPeriodic.compare_exchange_strong(deadline, now + periodicDelay) ? stage : 0;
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
