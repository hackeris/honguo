// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

namespace honguo {

// Debug-only page shared by an isolated session and its supervisor.
// No allocation or I/O from the signal handler, even if the guest exits
// without returning from its first page fault.
struct FetchStats {
    std::atomic<uint64_t> pc{}, target{};
    std::atomic<unsigned> faults{}, live{}, stage{};
    std::atomic<int> code{};
};
static_assert(std::atomic<uint64_t>::is_always_lock_free && std::atomic<int>::is_always_lock_free);
inline FetchStats *fetchStats = nullptr;

} // namespace honguo
