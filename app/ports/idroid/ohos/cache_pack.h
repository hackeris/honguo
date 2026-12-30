// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "cache_history.h"
#include "index_window.h"
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <sys/mman.h>

namespace honguo::cache_text {

// Do not touch the sparse guest addresses while filling the pack.
// The first loader refresh provides the already pinned, read-only file
// descriptors. The ranges stay valid until the image is discarded.
class PackSources {
    struct Source {
        int fd;
        uintptr_t start;
        size_t length;
        dev_t device;
        ino_t inode;
        uint64_t offset;
    };
    Source sources[192]{};
    unsigned used = 0;
public:
    void reset() { used = 0; }
    void remember(int fd, uintptr_t start, size_t length, dev_t device, ino_t inode, uint64_t offset)
    {
        if (fd < 0 || used == std::size(sources) || !length) return;
        for (unsigned i = 0; i < used; ++i)
            if (sources[i].start == start) return;
        sources[used++] = {fd, start, length, device, inode, offset};
    }

    bool read(void *dest, uintptr_t address, size_t length) const
    {
        for (unsigned i = 0; i < used; ++i) {
            const auto &src = sources[i];
            if (address < src.start || length > src.length || address - src.start > src.length - length)
                continue;
            if (!sameSource(src.fd, src.device, src.inode, src.offset, src.length)) return false;
            const uint64_t pos = src.offset + (address - src.start);
            size_t done = 0;
            while (done < length) {
                ssize_t n = pread(src.fd, static_cast<char *>(dest) + done, length - done, pos + done);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) return false;
                done += n;
            }
            return true;
        }
        return false;
    }
};
inline PackSources packSources;

// The leader warms up to 64 MiB for its children. At the final virtual
// addresses a handful of anonymous pages in each 2 MiB range can cost
// every fork a leaf table, including tasks which never run this code.
// Pack RX copies side by side outside the guest. Each process keeps the
// original file view until its first instruction fetch in that range.
//
// Every entry point is covered by the existing cache gate. No allocation,
// new descriptor or cross-process lock is needed in the fetch handler.
class Pack {
public:
    static constexpr unsigned capacity = (64u << 20) / page;
    static constexpr unsigned span = (2u << 20) / page;
    static constexpr unsigned windows = extent / (2u << 20);
    static_assert(capacity % 64 == 0 && windows * span == extent / page);
    static_assert(capacity < UINT16_MAX && span <= UINT8_MAX && span % 64 == 0);

    struct Run {
        uint16_t first;    // Offset in the compact mapping, in guest pages.
        uint16_t previous; // One-based entry in this 2 MiB window.
        uint8_t lane;
        uint8_t count;
    };

private:
    uint8_t *arena = nullptr;
    unsigned used = 0;
    unsigned runs = 0;
    Run list[capacity]{};
    uint16_t head[windows]{};
    // A moved page leaves a hole which a host thread may reuse. Never
    // unmap that address on image reset, even if it looks anonymous.
    uint64_t moved[capacity / 64]{};

    bool hole(unsigned pos) const { return moved[pos / 64] & (UINT64_C(1) << (pos % 64)); }

public:
    bool containsWindow(size_t index) const { return index / span < windows && head[index / span] != 0; }

    // Only launchd appends, and only to the unused tail of the reservation.
    // The callback fills and publishes as RX before the run becomes visible.
    template<class Publish>
    bool append(size_t index, unsigned count, Publish publish)
    {
        if (!count || count > capacity - used || index >= extent / page ||
            count > span - index % span) return false;
        if (!arena) {
            void *p = mmap(nullptr, capacity * page, PROT_NONE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            if (p == MAP_FAILED) return false;
            arena = static_cast<uint8_t *>(p);
        }
        uint8_t *p = arena + used * page;
        if (mprotect(p, count * page, PROT_READ | PROT_WRITE)) return false;
        if (!publish(p)) {
            (void)mprotect(p, count * page, PROT_NONE);
            return false;
        }
        auto &chain = head[index / span];
        list[runs] = {static_cast<uint16_t>(used), chain, static_cast<uint8_t>(index % span),
                      static_cast<uint8_t>(count)};
        chain = static_cast<uint16_t>(++runs);
        used += count;
        return true;
    }

    // A single recorded run never crosses a window or a publication
    // boundary. Guest remaps can split one after recording it. Stop at
    // either edge of the still-valid subrange around the faulting PC.
    template<class Eligible>
    size_t activate(size_t index, size_t &first, Eligible eligible)
    {
        if (index >= extent / page || !eligible(index)) return 0;
        for (unsigned id = head[index / span]; id; id = list[id - 1].previous) {
            const Run &run = list[id - 1];
            const size_t start = index - index % span + run.lane;
            if (index < start || index >= start + run.count) continue;
            size_t lo = index, hi = index + 1;
            while (lo > start && eligible(lo - 1)) --lo;
            while (hi < start + run.count && eligible(hi)) ++hi;
            const unsigned offset = static_cast<unsigned>(run.first + lo - start);
            for (size_t i = 0; i < hi - lo; ++i)
                if (hole(offset + i)) return 0;
            const size_t bytes = (hi - lo) * page;
            if (mremap(arena + offset * page, bytes, bytes, MREMAP_MAYMOVE | MREMAP_FIXED,
                       reinterpret_cast<void *>(base + lo * page)) == MAP_FAILED) return 0;
            for (size_t i = 0; i < hi - lo; ++i)
                moved[(offset + i) / 64] |= UINT64_C(1) << ((offset + i) % 64);
            first = lo;
            return hi - lo;
        }
        return 0;
    }

    void reset()
    {
        if (!arena) return;
        for (unsigned i = 0; i < capacity;) {
            if (hole(i)) { ++i; continue; }
            const unsigned lo = i++;
            while (i < capacity && !hole(i)) ++i;
            munmap(arena + lo * page, (i - lo) * page);
        }
        arena = nullptr;
        runs = used = 0;
        memset(moved, 0, sizeof moved);
        memset(head, 0, sizeof head);
    }
};
inline Pack pack;

} // namespace honguo::cache_text
