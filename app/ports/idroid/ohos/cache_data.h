// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "cache_gate.h"
#ifdef HONGUO_DEBUG_FAULTS
#include "log.h"
#include "cache_profile.h"
#endif
#include "cache_pager.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <new>
#include <sys/mman.h>

namespace honguo::cache_data {

// Keep guest data permissions independent of executable cache pages.
// The shared bitmap records first access only, while protections and
// mapping lifetimes are per-process. All offsets use Darwin's 16 KiB pages.
using cache_pager::page;
using cache_pager::limit;
using cache_pager::group;
struct Region {
    uintptr_t base, length;
    size_t start, block;
    int protection, current;
};
struct Retry {
    pid_t tid;
    uintptr_t pc, address;
    unsigned generation;
};
inline unsigned generation{};
inline Retry retries[256]{};
struct Seen {
    std::atomic<unsigned> faults{}, changes{}, pages[2]{};
    std::atomic<uint64_t> bits[limit / 64]{};
};
inline Seen *seen = nullptr;
inline Region regions[256]{};
inline int count = 0;
enum Status : uint8_t { Off, Cold, Live, Dirty };
inline Status state[limit]{};
inline cache::Gate gate;
inline void lock() { gate.lock(); }
inline void unlock() { gate.unlock(); }
struct Guard {
    Guard() { lock(); }
    ~Guard() { unlock(); }
};

inline void reset()
{
    if (seen) munmap(seen, sizeof(Seen));
    seen = nullptr;
    count = 0;
    memset(state, Off, sizeof state);
}

inline bool diagnostics()
{
#ifdef HONGUO_DEBUG_FAULTS
    return idroid::log_on(idroid::Log::kLoad);
#else
    return false;
#endif
}

template<class Mapping> bool begin(const Mapping *maps, int n, bool observe = diagnostics())
{
    if (count || n < 1 || n > 256) return false;
    size_t first = 0, block = 0;
    for (int i = 0; i < n; ++i) {
        const auto &m = maps[i];
        if (!m.size || m.size > UINTPTR_MAX - m.addr || (m.addr | m.size) % page ||
            (m.init_prot != PROT_READ && m.init_prot != (PROT_READ | PROT_WRITE)) ||
            m.size / page > limit - first) return false;
        regions[i] = {m.addr, m.size, first, block, static_cast<int>(m.init_prot), static_cast<int>(m.init_prot)};
        first += m.size / page;
        block += (m.size / page + group - 1) / group;
    }
    // Keep the original page and block offsets even if subcaches arrived
    // out of order. The fault handler only needs a binary search by VA.
    std::sort(regions, regions + n, [](const Region &a, const Region &b) { return a.base < b.base; });
    for (int i = 1; i < n; ++i)
        if (regions[i].base - regions[i - 1].base < regions[i - 1].length) return false;
    // Measurement is optional. Failing to allocate statistics must not
    // disable the pager or fall back to eager materialization.
    if (observe) {
        void *p = mmap(nullptr, sizeof(Seen), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED) seen = new (p) Seen{};
    }
    count = n;
    return true;
}

// First region whose exclusive end is past address. begin() ensures the
// ranges are sorted, non-overlapping and their ends cannot wrap.
inline int firstAfter(uintptr_t address)
{
    if (!count || address >= regions[count - 1].base + regions[count - 1].length) return count;
    if (address < regions[0].base) return 0;
    int lo = 0, hi = count;
    while (lo < hi) {
        const int mid = lo + (hi - lo) / 2;
        if (address < regions[mid].base + regions[mid].length) hi = mid;
        else lo = mid + 1;
    }
    return lo;
}

inline Region *find(uintptr_t address)
{
    const int i = firstAfter(address);
    return i < count && regions[i].base <= address ? &regions[i] : nullptr;
}

// A new exec discards every process-private protection and dirty page.
inline bool track(uintptr_t base, size_t length, int protection, bool inaccessible = false)
{
    auto *r = find(base);
    if (!r || r->base != base || r->length != length || r->protection != protection) return false;
    r->current = protection;
    memset(state + r->start, Off, length / page);
    if (!inaccessible && mprotect(reinterpret_cast<void *>(base), length, PROT_NONE)) return false;
    memset(state + r->start, Cold, length / page);
    ++generation;
    return true;
}

inline void account(const Region &r, size_t index, bool change)
{
    if (!seen) return;
    constexpr auto order = std::memory_order_relaxed;
    const uint64_t mask = UINT64_C(1) << (index & 63);
    auto &word = seen->bits[index / 64];
    if (!(word.load(order) & mask) && !(word.fetch_or(mask, order) & mask)) {
        seen->pages[(r.protection & PROT_WRITE) != 0].fetch_add(1, order);
        if (change) seen->changes.fetch_add(1, order);
    }
}

// dyld switches __DATA_CONST between read-only and writable as a whole.
// A protection change alone says nothing about which bytes it actually uses.
inline bool protect(uintptr_t base, size_t length, int prot)
{
    if (!count || (prot != PROT_READ && prot != (PROT_READ | PROT_WRITE))) return false;
    auto *r = find(base);
    if (!r || r->base != base || r->length != length) return false;
#ifdef HONGUO_DEBUG_FAULTS
    cache_profile::Sample timing;
#endif
    Guard guard;
    const size_t end = length / page;
    auto *p = state + r->start;
    if (memchr(p, Off, end)) return false;
    if (prot == r->current) return true;
    // For originally read-only regions (__DATA_CONST / __TPRO_CONST), keep
    // clean Live pages PROT_READ even when current becomes RW so only actual
    // writes fault and transition to Dirty. Only Dirty pages need mprotect on
    // RO<->RW toggles. Writable regions (__DATA) mprotect Live and Dirty alike.
    const bool trackClean = r->protection == PROT_READ;
    for (size_t j = 0; j < end;) {
        const bool match = trackClean ? (p[j] == Dirty) : (p[j] == Live || p[j] == Dirty);
        if (!match) { ++j; continue; }
        const size_t first = j++;
        while (j < end && (trackClean ? (p[j] == Dirty) : (p[j] == Live || p[j] == Dirty))) ++j;
        if (mprotect(reinterpret_cast<void *>(base + first * page), (j - first) * page, prot)) return false;
    }
    r->current = prot;
    ++generation;
#ifdef HONGUO_DEBUG_FAULTS
    timing.finish(cache_profile::launch.protect);
#endif
    return true;
}

// Before handing off to a general VM operation remove pending restrictions.
// If that operation fails, the original mapping must remain accessible.
inline void forget(uintptr_t base, size_t length)
{
    if (!count || !length) return;
    const auto end = length > UINTPTR_MAX - base ? UINTPTR_MAX : base + length;
    if (end <= regions[0].base) return;
    for (int i = firstAfter(base); i < count; ++i) {
        const auto &r = regions[i];
        if (end <= r.base) break;
        const auto lo = base <= r.base ? 0 : (base - r.base) / page;
        const auto hi = end >= r.base + r.length ? r.length / page : (end - r.base + page - 1) / page;
        Guard guard;
        for (size_t j = lo; j < hi;) {
            if (state[r.start + j] != Cold &&
                !(r.protection == PROT_READ && (r.current & PROT_WRITE) && state[r.start + j] == Live)) {
                ++j;
                continue;
            }
            const bool needPager = state[r.start + j] == Cold;
            const size_t first = j++;
            while (j < hi && (needPager ? state[r.start + j] == Cold
                                        : (r.protection == PROT_READ && (r.current & PROT_WRITE) &&
                                           state[r.start + j] == Live)))
                ++j;
            // Never expose an unfilled template hole, even on a failed
            // remap. A malformed fixup is fatal to the requesting task.
            if (needPager) {
                for (size_t k = first / group; k <= (j - 1) / group; ++k)
                    if (!cache_pager::request(r.block + k)) _exit(126);
            }
            if (mprotect(reinterpret_cast<void *>(r.base + first * page), (j - first) * page, r.current))
                _exit(126);
        }
        if (seen) {
            for (size_t j = lo; j < hi; ++j)
                if (state[r.start + j] == Cold) account(r, r.start + j, true);
        }
        memset(state + r.start + lo, Off, hi - lo);
    }
}

// Collapse clean read-only __DATA_CONST / __AUTH_CONST regions back into
// PROT_NONE VMAs backed by the shared memfd template so leaf page tables from
// startup reads are released. Pages marked Dirty (actually written while RW)
// and Off pages are preserved; whole clean regions or >= 2 MiB clean runs
// around Dirty/Off pages are remapped to PROT_NONE and reset to Cold.
inline size_t refreshReadOnly(int memfd)
{
    constexpr size_t minRun = (2u << 20) / page;
    if (!count || memfd < 0) return 0;
    Guard guard;
    size_t collapsed = 0;
    for (int i = 0; i < count; ++i) {
        const auto &r = regions[i];
        if (r.current != PROT_READ) continue;
        const size_t pages = r.length / page;
        auto *p = state + r.start;
        for (size_t j = 0; j < pages;) {
            if (p[j] == Off || p[j] == Dirty) { ++j; continue; }
            const size_t lo = j++;
            bool hasLive = p[lo] == Live;
            while (j < pages && p[j] != Off && p[j] != Dirty) {
                if (p[j] == Live) hasLive = true;
                ++j;
            }
            const size_t run = j - lo;
            if (!hasLive) continue;
            if (run < pages && run < minRun) continue;
            const uintptr_t addr = r.base + lo * page;
            if (mmap(reinterpret_cast<void *>(addr), run * page, PROT_NONE,
                     MAP_PRIVATE | MAP_FIXED, memfd, static_cast<off_t>(addr)) == MAP_FAILED)
                continue;
            memset(p + lo, Cold, run);
            ++collapsed;
        }
    }
    if (collapsed) ++generation;
    return collapsed;
}

inline bool fault(int code, uintptr_t pc, uintptr_t address, uint32_t esr)
{
    if (code != SEGV_ACCERR || !count || pc == address) return false;
    auto *r = find(address);
    if (!r || (esr && (esr >> 26) != 0x24)) return false;
    const auto offset = (address - r->base) / page;
#ifdef HONGUO_DEBUG_FAULTS
    cache_profile::Sample timing;
#endif
    Guard guard;
    const bool write = (esr & (1u << 6)) != 0;
    if (write && !(r->current & PROT_WRITE)) return false;
    auto &s = state[r->start + offset];
    if (s == Off) return false;
    if (s == Live && r->protection == PROT_READ && (r->current & PROT_WRITE) && (write || !esr)) {
        // First actual write to a clean PROT_READ page while the region is
        // temporarily writable: upgrade just this page to RW and mark Dirty.
        if (mprotect(reinterpret_cast<void *>(r->base + offset * page), page, r->current))
            return false;
        s = Dirty;
        if (seen) seen->faults.fetch_add(1, std::memory_order_relaxed);
#ifdef HONGUO_DEBUG_FAULTS
        timing.finish(cache_profile::launch.data);
#endif
        ++generation;
        return true;
    }
    if (s == Live || s == Dirty) {
        // A simultaneous fault may have been resolved by another thread.
        // Retry it once, including on kernels which supply no ESR. Never
        // loop on a real fault in an already populated mapping.
        const auto tid = static_cast<pid_t>(syscall(SYS_gettid));
        auto &last = retries[static_cast<unsigned>(tid) % 256];
        if (last.tid == tid && last.pc == pc && last.address == address && last.generation == generation)
            return false;
        last = {tid, pc, address, generation};
        return true;
    }
    if (!cache_pager::request(r->block + offset / group)) return false;
    size_t lo = offset, hi = offset + 1;
    while (lo % group && state[r->start + lo - 1] == Cold) --lo;
    while (hi % group && hi < r->length / page && state[r->start + hi] == Cold) ++hi;
    const bool deferWrite = r->protection == PROT_READ && (r->current & PROT_WRITE) && esr && !write;
    const int mapProt = deferWrite ? PROT_READ : r->current;
    const Status nextStatus = (mapProt & PROT_WRITE) ? Dirty : Live;
    if (mprotect(reinterpret_cast<void *>(r->base + lo * page), (hi - lo) * page, mapProt)) return false;
    for (size_t j = lo; j < hi; ++j) {
        state[r->start + j] = nextStatus;
        account(*r, r->start + j, false);
    }
    if (seen) seen->faults.fetch_add(1, std::memory_order_relaxed);
#ifdef HONGUO_DEBUG_FAULTS
    timing.finish(cache_profile::launch.data);
#endif
    ++generation;
    return true;
}

} // namespace honguo::cache_data
