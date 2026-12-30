// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "launch_clock.h"
#include <cstdint>

namespace honguo {

// A --time-guest call may never return. Include its current receive in
// macos-stacks without acquiring IPC locks from the stack dump signal.
// The interrupted thread is the only writer; the handler runs on that
// same thread. Keep the storage trivial (ThreadHost blocks are reused).
struct MachPending {
    uint64_t since;
    uint32_t rcv, sent;
    int32_t target;
    static_assert(__atomic_always_lock_free(sizeof(uint64_t), nullptr));
    static_assert(__atomic_always_lock_free(sizeof(uint32_t), nullptr));

    void clear() { __atomic_store_n(&since, 0, __ATOMIC_RELEASE); }

    void begin(uint64_t start, uint32_t port, uint32_t message, int32_t destination)
    {
        __atomic_store_n(&rcv, port, __ATOMIC_RELAXED);
        __atomic_store_n(&sent, message, __ATOMIC_RELAXED);
        __atomic_store_n(&target, destination, __ATOMIC_RELAXED);
        __atomic_store_n(&since, start, __ATOMIC_RELEASE);
    }

    template<typename Write>
    void report(int tid, Write write) const
    {
        const auto start = __atomic_load_n(&since, __ATOMIC_ACQUIRE);
        if (!start) return;
        const auto now = monotonicUs();
        // target is the receive-right holder at send time. It may change
        // before the receive completes. -1 also covers receive-only calls.
        write("host-receive tid=%d waitUs=%llu port=%u sent=%u to=%d", tid,
              now > start ? now - start : 0ULL, __atomic_load_n(&rcv, __ATOMIC_RELAXED),
              __atomic_load_n(&sent, __ATOMIC_RELAXED), __atomic_load_n(&target, __ATOMIC_RELAXED));
    }
};

} // namespace honguo
