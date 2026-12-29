// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "code_pages.h"
#include <atomic>
#include <csignal>
#ifdef HONGUO_DEBUG_FAULTS
#include "fetch_stats.h"
#endif
#include <cstring>

// Only immutable, verified Mac cache text is eligible. Keep the original
// bytes readable and file-backed until the guest actually executes a page.
// Regular file mappings are never made executable. A new private code page
// is published RX before it is moved atomically into the guest range.
namespace honguo::cache_text {

constexpr uintptr_t base = 0x180000000ull;
constexpr uintptr_t extent = 8ull << 30;
constexpr size_t page = 16384;
enum State : uint8_t { Absent, Cold, Live };
inline State pages[extent / page]{};
inline std::atomic_flag gate = ATOMIC_FLAG_INIT;

// The fault path takes no allocator, libc++ or guest VM locks. The fork
// hooks also take this gate, so the child always sees a completed move.
inline void lock()
{
    while (gate.test_and_set(std::memory_order_acquire)) asm volatile("yield");
}
inline void unlock() { gate.clear(std::memory_order_release); }

struct Guard {
    Guard() { lock(); }
    ~Guard() { unlock(); }
};

inline bool eligible(uint64_t addr, uint64_t len)
{
    return len && !(addr % page) && !(len % page) && addr >= base &&
        addr - base < extent && len <= extent - (addr - base);
}

// Called by the loader before guest threads are runnable.
inline void reset() { memset(pages, 0, sizeof pages); }
inline bool track(uint64_t addr, uint64_t len)
{
    if (!eligible(addr, len)) return false;
    memset(pages + (addr - base) / page, Cold, len / page);
    return true;
}

// Revocation is synchronous with a concurrent fetch. In particular a
// guest munmap or mprotect must never be mistaken for a first execution.
inline void forget(uint64_t addr, uint64_t len)
{
    if (!len || addr >= base + extent || (addr < base && len <= base - addr)) return;
    const uint64_t lo = addr <= base ? 0 : (addr - base) / page;
    const uint64_t hi = len >= base + extent - addr ? extent / page : (addr + len - base + page - 1) / page;
    Guard guard;
    memset(pages + lo, Absent, hi - lo);
}

// The loader may scan a whole image for thread register reads. Drop clean
// reads as each subcache finishes, excluding code pages changed by fixups.
inline void release_reads(uint64_t addr, uint64_t len)
{
    if (!eligible(addr, len)) return;
    const auto first = (addr - base) / page;
    const auto end = first + len / page;
    for (auto i = first; i < end;) {
        if (pages[i] != Cold) { ++i; continue; }
        auto lo = i++;
        while (i < end && pages[i] == Cold) ++i;
        madvise(reinterpret_cast<void *>(base + lo * page), (i - lo) * page, MADV_DONTNEED);
    }
}

inline bool fault(int code, uintptr_t pc, uintptr_t address)
{
#ifdef HONGUO_DEBUG_FAULTS
    if (fetchStats) {
        fetchStats->faults.fetch_add(1, std::memory_order_relaxed);
        fetchStats->pc.store(pc, std::memory_order_relaxed);
        fetchStats->target.store(address, std::memory_order_relaxed);
        fetchStats->code.store(code, std::memory_order_relaxed);
        fetchStats->stage.store(1, std::memory_order_relaxed);
    }
#endif
    if (code != SEGV_ACCERR || address != pc || (pc & 3) || pc - base >= extent) return false;
    const size_t index = (pc - base) / page;
    Guard guard;
    if (pages[index] == Absent) return false;
    if (pages[index] == Live) return true; // another thread handled the same instruction fetch
    void *at = reinterpret_cast<void *>(base + index * page);
    void *copy = mmap(nullptr, page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (copy == MAP_FAILED) return false;
#ifdef HONGUO_DEBUG_FAULTS
    if (fetchStats) fetchStats->stage.store(2, std::memory_order_relaxed);
#endif
    memcpy(copy, at, page);
    if (publish_code(copy, page, PROT_READ | PROT_EXEC) ||
        mremap(copy, page, page, MREMAP_MAYMOVE | MREMAP_FIXED, at) == MAP_FAILED) {
        munmap(copy, page);
        return false;
    }
    pages[index] = Live;
#ifdef HONGUO_DEBUG_FAULTS
    if (fetchStats) {
        fetchStats->stage.store(3, std::memory_order_relaxed);
        fetchStats->live.fetch_add(1, std::memory_order_relaxed);
    }
#endif
    return true;
}

} // namespace honguo::cache_text
