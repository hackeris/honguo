// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "cache_pending.h"
#include <atomic>
#include <cstdint>
#include <new>
#include <sys/mman.h>
#include <unistd.h>

namespace honguo::cache_text {

constexpr uintptr_t base = 0x180000000ull;
constexpr uintptr_t extent = 8ull << 30;
constexpr size_t page = 16384;
// A pair of related daemons can share a framework that the next dozen
// children never execute. Require one more fetch before paying for a
// permanent mapping inherited by every subsequent task.
constexpr unsigned shareAfter = 3;

// The only cross-process information is page popularity. Each process
// publishes its own verified cache bytes. Child writes cannot contribute
// instructions or change the protections of the parent's mappings.
struct History {
    std::atomic<uint8_t> hits[extent / page]{};
    cache::Pending<extent / page> requested;
    std::atomic<unsigned> copies{}, repeats{}, warmed{}, forks{};
    // Keep this field in both builds. The supervisor and ikernel use
    // different diagnostics macros but share the exact same structure.
    // 2 MiB windows first populated or prepared by warming. Coverage is
    // not a kernel memory charge. Count moves separately from new copies.
    std::atomic<unsigned> warmWindows{}, packed{}, activated{};
    bool observe = false;

    void touch(size_t index)
    {
        constexpr auto order = std::memory_order_relaxed;
        if (observe) copies.fetch_add(1, order);
        if (hits[index].load(order) < shareAfter) {
            const unsigned previous = hits[index].fetch_add(1, order);
            if (!previous) return;
            if (previous + 1 == shareAfter) requested.post(index);
        }
        if (observe) repeats.fetch_add(1, order);
    }
};
static_assert(std::atomic<uint8_t>::is_always_lock_free && std::atomic<uint64_t>::is_always_lock_free);

inline History *history = nullptr;
inline pid_t leader = -1;

struct Session {
    explicit Session(bool enabled, bool observe = false)
    {
        if (!enabled) return;
        void *p = mmap(nullptr, sizeof(History), PROT_READ | PROT_WRITE,
                       MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED) {
            history = new (p) History{};
            history->observe = observe;
        }
    }
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
    void child() const { leader = getpid(); }
    ~Session()
    {
        if (history) munmap(history, sizeof(History));
        history = nullptr;
        leader = -1;
    }
};

} // namespace honguo::cache_text
