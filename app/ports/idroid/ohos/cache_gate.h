// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace honguo::cache {

// Process-private and usable in the synchronous fault path. The owner
// may be waiting for file I/O or a relocation from another process.
// Sleep on contention instead of repeatedly issuing atomic writes.
// The fork hooks enter each gate before fork and release both copies.
class Gate {
    static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t));
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    enum : uint32_t { Free, Held, Contended };
    std::atomic<uint32_t> state{Free};

public:
    void lock()
    {
        uint32_t expected = Free;
        if (state.compare_exchange_strong(expected, Held, std::memory_order_acquire,
                                          std::memory_order_relaxed)) return;
        const int saved = errno;
        while (state.exchange(Contended, std::memory_order_acquire) != Free) {
            syscall(SYS_futex, &state, FUTEX_WAIT_PRIVATE, Contended, nullptr, nullptr, 0);
        }
        errno = saved;
    }
    void unlock()
    {
        if (state.exchange(Free, std::memory_order_release) == Contended) {
            const int saved = errno;
            syscall(SYS_futex, &state, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
            errno = saved;
        }
    }
};

} // namespace honguo::cache
