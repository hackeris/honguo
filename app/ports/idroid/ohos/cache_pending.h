// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace honguo::cache {

// Many producers in forked tasks, one consumer. Index the populated
// words, so a wake for one block does not scan the entire shared cache.
// A publication racing a drain can leave a redundant hint, never a lost
// request. Publish the hint even if an earlier producer set the same bit
// and died before publishing its hint.
template<size_t Bits>
class Pending {
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    static constexpr size_t words = (Bits + 63) / 64;
    static constexpr size_t groups = (words + 63) / 64;
    std::atomic<uint64_t> nonempty[groups]{};
    std::atomic<uint64_t> bits[words]{};

    void mark(size_t word, uint64_t mask)
    {
        nonempty[word / 64].fetch_or(mask, std::memory_order_release);
    }

public:
    void post(size_t index)
    {
        if (index >= Bits) return;
        const size_t word = index / 64;
        bits[word].fetch_or(UINT64_C(1) << (index % 64), std::memory_order_relaxed);
        mark(word, UINT64_C(1) << (word % 64));
    }

    // The visitor clears bits from 'pending' as it processes them.
    // Returning false restores leftovers and stops this pass.
    template<class Visitor>
    void drain(Visitor visit)
    {
        for (size_t i = 0; i < groups; ++i) {
            if (!nonempty[i].load(std::memory_order_acquire)) continue;
            uint64_t active = nonempty[i].exchange(0, std::memory_order_acquire);
            while (active) {
                const auto word = i * 64 + __builtin_ctzll(active);
                active &= active - 1;
                if (word >= words) continue;
                auto pending = bits[word].exchange(0, std::memory_order_relaxed);
                if (!pending) continue;
                const bool more = visit(word, pending);
                if (pending) {
                    bits[word].fetch_or(pending, std::memory_order_relaxed);
                    mark(word, UINT64_C(1) << (word % 64));
                }
                if (!more) {
                    if (active) mark(word, active);
                    return;
                }
            }
        }
    }
};

} // namespace honguo::cache
