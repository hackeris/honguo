// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "cache_gate.h"
#include "code_pages.h"
#include "cache_history.h"
#include "cache_pack.h"
#include "cache_read.h"
#include <algorithm>
#include <atomic>
#include <csignal>
#include <vector>
#ifdef HONGUO_DEBUG_FAULTS
#include "fetch_stats.h"
#include "cache_profile.h"
#include "cache_data.h"
#endif
#include <cstring>

// Only immutable, verified Mac cache text is eligible. Keep the original
// bytes readable and file-backed until the guest actually executes a page.
// Regular file mappings are never made executable. A new private code page
// is published RX before it is moved atomically into the guest range.
namespace honguo::cache_text {

enum State : uint8_t { Absent, Cold, Live, Packed };
inline State pages[extent / page]{};
inline cache::Gate gate;
// Protected by the cache gate. A fork inherits the count and the exact
// same set of translated pages. A new image can often keep that view.
inline unsigned publishedSinceRefresh{};

// The guest side of a packed page is still the unmodified, read-only
// source. Refreshing it must not invalidate the translated copy.
inline bool fileBacked(size_t i) { return pages[i] == Cold || pages[i] == Packed; }

// Hold only validated TPIDRRO_EL0 sites from the cache index. Keep the
// fault path independent of the vector and its allocator. The loader
// freezes the sorted array before starting any guest thread.
inline std::vector<uint64_t> threadSites;
inline const uint64_t *threadReads = nullptr;
inline size_t readCount = 0;

inline bool deferThreadRead(uint64_t pc, uint32_t reg)
{
    if ((pc & 3) || reg >= 31 || pc - base >= extent || pages[(pc - base) / page] != Cold)
        return false;
    threadSites.push_back((pc << 5) | reg);
    return true;
}

inline void finishThreadReads()
{
    std::sort(threadSites.begin(), threadSites.end());
    threadSites.erase(std::unique(threadSites.begin(), threadSites.end()), threadSites.end());
    threadReads = threadSites.data();
    readCount = threadSites.size();
}

inline bool translateThreadReads(uintptr_t start, void *copy)
{
    size_t lo = 0, hi = readCount;
    while (lo < hi) {
        const auto middle = lo + (hi - lo) / 2;
        if ((threadReads[middle] >> 5) < start) lo = middle + 1;
        else hi = middle;
    }
    for (; lo < readCount; ++lo) {
        const uint64_t pc = threadReads[lo] >> 5;
        if (pc >= start + page) break;
        const auto reg = static_cast<uint32_t>(threadReads[lo] & 31);
        auto &word = static_cast<uint32_t *>(copy)[(pc - start) / 4];
        if (word != (0xd53bd060u | reg)) return false;
        word = 0xaa1203e0u | reg; // mov xN,x18, as in the main image
    }
    return true;
}

// The fault path takes no allocator, libc++ or guest VM locks. The fork
// hooks also take this gate, so the child always sees a completed move.
inline void lock() { gate.lock(); }
inline void unlock() { gate.unlock(); }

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
inline void reset()
{
    pack.reset();
    packSources.reset();
    cache_read::linkEdit.length = 0;
    threadReads = nullptr;
    readCount = 0;
    threadSites.clear();
    publishedSinceRefresh = 0;
    memset(pages, 0, sizeof pages);
}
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
    cache_read::linkEdit.forget(addr, len);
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
        if (!fileBacked(i)) { ++i; continue; }
        auto lo = i++;
        while (i < end && fileBacked(i)) ++i;
        madvise(reinterpret_cast<void *>(base + lo * page), (i - lo) * page, MADV_DONTNEED);
    }
}

// Caller holds the cache gate and checked the state of the source mapping.
inline bool materialize(size_t index, size_t count = 1, bool compact = false)
{
    if (!count || count > 64 || index > extent / page - count) return false;
    const size_t bytes = count * page;
    void *at = reinterpret_cast<void *>(base + index * page);
    auto publish = [&](void *copy) {
        if (!compact || !packSources.read(copy, base + index * page, bytes))
            memcpy(copy, at, bytes);
        for (size_t offset = 0; offset < bytes; offset += page)
            if (!translateThreadReads(base + index * page + offset, static_cast<char *>(copy) + offset))
                return false;
        return !publish_code(copy, bytes, PROT_READ | PROT_EXEC);
    };
    if (compact && pack.append(index, static_cast<unsigned>(count), publish)) {
        memset(pages + index, Packed, count);
        return true;
    }
    void *copy = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (copy == MAP_FAILED) return false;
    if (!publish(copy) ||
        mremap(copy, bytes, bytes, MREMAP_MAYMOVE | MREMAP_FIXED, at) == MAP_FAILED) {
        munmap(copy, bytes);
        return false;
    }
    memset(pages + index, Live, count);
    publishedSinceRefresh += count;
    return true;
}

// Called by the loader at exec, while still single-threaded. De-anonymize
// only translated pages: each contiguous Live run goes back to the
// verified, read-only source file. Packed, Cold and Absent pages are never
// touched, and neither are pack or packSources.
inline void reset_live_for_exec(int pinned, uintptr_t start, size_t len, uint64_t file_off, bool random)
{
    if (pinned < 0 || !eligible(start, len) || file_off % page) return;
    const auto first = (start - base) / page;
    const auto end = first + len / page;
    for (auto i = first; i < end;) {
        if (pages[i] != Live) { ++i; continue; }
        const auto lo = i++;
        while (i < end && pages[i] == Live) ++i;
        void *at = reinterpret_cast<void *>(base + lo * page);
        const size_t bytes = (i - lo) * page;
        if (mmap(at, bytes, PROT_READ, MAP_PRIVATE | MAP_FIXED, pinned,
                 static_cast<off_t>(file_off + (lo - first) * page)) == MAP_FAILED)
            continue;
        if (random) (void)madvise(at, bytes, MADV_RANDOM);
        memset(pages + lo, Cold, i - lo);
    }
}

// Called with the VM lock and cache gate held in launchd. Publish adjacent
// hot pages in a single mapping to avoid inheriting a VMA per page. Never
// cross an unrequested, live or revoked page.
inline void warm()
{
    constexpr auto order = std::memory_order_relaxed;
#ifdef HONGUO_DEBUG_FAULTS
    // Standalone VM tests do not run the application supervisor.
    static pid_t owner = -1;
    static unsigned forks = 0;
    if (owner < 0) owner = getpid();
    if (cache_data::diagnostics() && owner == getpid()) {
        cache_read::trace(++forks);
        if (const auto *p = cache_data::seen; p && !(forks % 5)) {
            ILOG(kLoad, "host-data fork=%u roKiB=%u rwKiB=%u changedKiB=%u faults=%u", forks,
                 p->pages[0].load() * 16, p->pages[1].load() * 16, p->changes.load() * 16, p->faults.load());
        }
    }
#endif
    if (!history || leader != getpid()) return;
    history->forks.fetch_add(1, order);
    constexpr unsigned maxPages = Pack::capacity;
    const unsigned prior = history->warmed.load(order);
    if (prior >= maxPages) return;
    unsigned budget = maxPages - prior;
    if (budget > 64) budget = 64;
    history->requested.drain([&](size_t slot, uint64_t &pending) {
        while (pending && budget) {
            const unsigned first = __builtin_ctzll(pending);
            const size_t index = slot * 64 + first;
            pending &= pending - 1;
            if (pages[index] != Cold) continue;
            unsigned count = 1;
            while (count < budget && first + count < 64 &&
                   (pending & (UINT64_C(1) << (first + count))) && pages[index + count] == Cold) {
                pending &= pending - 1;
                ++count;
            }
            // Reuse an existing guest leaf table if launchd already
            // executed in this window, otherwise defer the guest mapping.
            constexpr size_t span = Pack::span;
            const bool compact = !memchr(pages + (index / span) * span, Live, span);
#ifdef HONGUO_DEBUG_FAULTS
            const bool fresh = compact && !pack.containsWindow(index);
#endif
            if (!materialize(index, count, compact)) return false;
#ifdef HONGUO_DEBUG_FAULTS
            if (fresh) history->warmWindows.fetch_add(1, order);
            if (pages[index] == Packed) history->packed.fetch_add(count, order);
#endif
            history->warmed.fetch_add(count, order);
            budget -= count;
        }
        return budget != 0;
    });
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
#ifdef HONGUO_DEBUG_FAULTS
    cache_profile::Sample timing;
#endif
    Guard guard;
    if (pages[index] == Absent) return false;
    if (pages[index] == Live) return true; // another thread handled the same instruction fetch
#ifdef HONGUO_DEBUG_FAULTS
    if (fetchStats) fetchStats->stage.store(2, std::memory_order_relaxed);
#endif
    if (pages[index] == Packed) {
        size_t first = index;
        const auto count = pack.activate(index, first, [](size_t i) { return pages[i] == Packed; });
        if (!count) return false;
        memset(pages + first, Live, count);
#ifdef HONGUO_DEBUG_FAULTS
        timing.finish(cache_profile::launch.packed);
        if (history) history->activated.fetch_add(count, std::memory_order_relaxed);
#endif
        publishedSinceRefresh += count;
    } else {
        if (!materialize(index)) return false;
        if (history) history->touch(index);
#ifdef HONGUO_DEBUG_FAULTS
        timing.finish(cache_profile::launch.cold);
#endif
    }
#ifdef HONGUO_DEBUG_FAULTS
    if (fetchStats) {
        fetchStats->stage.store(3, std::memory_order_relaxed);
        fetchStats->live.fetch_add(1, std::memory_order_relaxed);
    }
#endif
    return true;
}

} // namespace honguo::cache_text
