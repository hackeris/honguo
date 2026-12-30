// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "launch_clock.h"
#include <atomic>
#include <cerrno>
#include <unistd.h>

namespace honguo::cache_profile {

// --time-guest only. Charge elapsed time (including gate contention and
// scheduling) to the operation that handled a page. Totals across threads
// can overlap. Never format or emit a log from the fault path.
using Time = unsigned long long;
constexpr auto relaxed = std::memory_order_relaxed;
static_assert(std::atomic<Time>::is_always_lock_free);
static_assert(std::atomic<unsigned>::is_always_lock_free);
struct Metric {
    std::atomic<Time> us{};
    std::atomic<unsigned> calls{};
    void reset() { us.store(0, relaxed); calls.store(0, relaxed); }
    void add(Time elapsed)
    {
        us.fetch_add(elapsed, relaxed);
        calls.fetch_add(1, relaxed);
    }
};

struct Profile {
    static constexpr Time interval = 500000;
    static constexpr Time window = 8000000;
    std::atomic<Time> next{};
    Time start{};
    Metric cold, packed, data, protect;

    // Called when entering dyld, before issuing any guest operations.
    void reset(Time enter = 0)
    {
        next.store(0, relaxed);
        if (!enter) return;
        start = enter;
        cold.reset();
        packed.reset();
        data.reset();
        protect.reset();
        next.store(enter + interval, std::memory_order_release);
    }

    bool claim(Time now)
    {
        auto due = next.load(std::memory_order_acquire);
        if (!due || now < due) return false;
        const auto following = now - start < window ? now + interval : 0;
        return next.compare_exchange_strong(due, following, relaxed);
    }

    // Use existing traps only. A long wait can skip intervals.
    template<typename Write>
    void report(Write write)
    {
        if (!next.load(relaxed)) return;
        const int saved = errno;
        const auto now = monotonicUs();
        if (claim(now)) {
            write("host-cache host=%d elapsedUs=%llu cold=%u coldUs=%llu packed=%u packedUs=%llu "
                  "data=%u dataUs=%llu protect=%u protectUs=%llu",
                  getpid(), now - start, cold.calls.load(relaxed), cold.us.load(relaxed),
                  packed.calls.load(relaxed), packed.us.load(relaxed), data.calls.load(relaxed),
                  data.us.load(relaxed), protect.calls.load(relaxed), protect.us.load(relaxed));
        }
        errno = saved;
    }
};
inline Profile launch;

struct Sample {
    Time start = launch.next.load(std::memory_order_acquire) ? monotonicUs() : 0;
    void finish(Metric &counter) const
    {
        if (!start) return;
        const auto end = monotonicUs();
        if (end >= start) counter.add(end - start);
    }
};

} // namespace honguo::cache_profile
