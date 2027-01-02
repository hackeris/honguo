// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "index_window.h"
#include <cerrno>
#include <cstdint>
#include <string>
#include <string_view>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#ifdef HONGUO_DEBUG_FAULTS
#include "log.h"
#endif

namespace honguo::cache_read {

// Replace an existing guest view with the verified source file. Nothing is
// faulted in here: the point is to drop the page-table entries that earlier
// reads of the same bytes left behind.
inline int remapReadOnly(uint64_t address, uint64_t length, uint64_t offset, int fd)
{
    void *at = mmap(reinterpret_cast<void *>(static_cast<uintptr_t>(address)), static_cast<size_t>(length),
                    PROT_READ, MAP_PRIVATE | MAP_FIXED, fd, static_cast<off_t>(offset));
    if (at == MAP_FAILED) return errno;
    (void)madvise(at, static_cast<size_t>(length), MADV_RANDOM);
    return 0;
}

// Read-only, non-executable shared-cache slices other than the large
// LINKEDIT subcache (__DATA_CONST and metadata of every subcache). dyld
// faults them in while it parses headers, fixups and symbols, so their
// source files stay pinned for the same bytes to be mapped back at startup.
// A guest VM change anywhere in a range retires that whole slice.
struct RoSlices {
    static constexpr unsigned kMax = 128;
    struct Slice {
        uint64_t address{}, length{}, offset{};
        dev_t device{};
        ino_t inode{};
        int pinned = -1;
    };
    Slice slices[kMax]{};
    unsigned count = 0;

    static bool aligned(uintptr_t start, size_t bytes, uint64_t pos)
    {
        return start && bytes && start <= UINTPTR_MAX - bytes && !((start | bytes | pos) & 0x3fff);
    }

    bool hasRoom() const
    {
        if (count < kMax) return true;
        for (unsigned i = 0; i < count; ++i)
            if (!slices[i].length) return true;
        return false;
    }

    bool remember(const struct stat &st, uintptr_t start, size_t bytes, uint64_t pos, int fd)
    {
        if (!aligned(start, bytes, pos) || fd < 0) return false;
        unsigned slot = count;
        for (unsigned i = 0; i < count; ++i)
            if (!slices[i].length) { slot = i; break; }
        if (slot >= kMax) return false;
        slices[slot] = {start, bytes, pos, st.st_dev, st.st_ino, fd};
        if (slot == count) ++count;
        return true;
    }

    void forget(uint64_t start, uint64_t bytes)
    {
        if (!bytes) return;
        for (unsigned i = 0; i < count; ++i) {
            auto &s = slices[i];
            if (s.length && start < s.address + s.length && (start >= s.address || bytes > s.address - start))
                s.length = 0;
        }
    }

    void reset() { count = 0; }

    // Optional page-table reclamation only. A missing pin, a source that no
    // longer matches, or a failed remap retires the slice instead of
    // reporting an error to the loader: a live guest keeps its existing view.
    // sameSource is checked before every mmap so a recycled fd is never used.
    int refresh(bool live = false)
    {
        (void)live;
        for (unsigned i = 0; i < count; ++i) {
            auto &s = slices[i];
            if (!s.length) continue;
            if (s.pinned < 0 ||
                !cache_text::sameSource(s.pinned, s.device, s.inode, s.offset, s.length) ||
                remapReadOnly(s.address, s.length, s.offset, s.pinned)) {
                s.length = 0;
                s.pinned = -1;
            }
        }
        return 0;
    }
};
inline RoSlices roSlices;

// dyld looks up symbols throughout the 1.6 GiB LINKEDIT subcache while
// launching each process. Do not treat these files as executable text.
// A guest VM change anywhere in the range retires the entire view.
struct LinkEdit {
    uint64_t address{}, length{}, offset{};
    dev_t device{};
    ino_t inode{};
    std::string source;
    int pinned = -1;

    bool remember(const char *path, const struct stat &st, uintptr_t start, size_t bytes, uint64_t pos)
    {
        if (!start || start > UINTPTR_MAX - bytes || bytes < (32u << 20) || ((start | bytes | pos) & 0x3fff) ||
            !std::string_view(path).ends_with(".dyldlinkedit")) return false;
        address = start;
        length = bytes;
        offset = pos;
        device = st.st_dev;
        inode = st.st_ino;
        source = path;
        pinned = -1;
        return true;
    }

    void forget(uint64_t start, uint64_t bytes)
    {
        if (bytes && length && start < address + length && (start >= address || bytes > address - start))
            length = 0;
        // cache_text::forget is the only caller; retire the read-only
        // slices atomically with the LINKEDIT view.
        roSlices.forget(start, bytes);
    }

    // Only a verified pinned source may replace the mapping after startup.
    // Replaces the LINKEDIT view and every recorded read-only slice. The
    // caller measures page tables after the text refresh, so host-refresh
    // reports what this frees as textOnly - after. Refreshing is optional:
    // an invalid pin, a changed source or a failed remap retires this view,
    // and refresh still returns 0 so a live guest is never aborted by fatal()
    // for a page-table optimization.
    int refresh(bool live = false)
    {
        if (length) {
            bool failed = false;
            if (pinned >= 0) {
                // sameSource is checked before every mmap.
                failed = !cache_text::sameSource(pinned, device, inode, offset, length) ||
                         remapReadOnly(address, length, offset, pinned);
            } else if (!live) {
                // Startup may reopen the path; openSource re-verifies the
                // device/inode/size before remapReadOnly maps it.
                const int fd = cache_text::openSource(source.c_str(), device, inode, offset, length);
                if (fd < 0) {
                    failed = true;
                } else {
                    failed = remapReadOnly(address, length, offset, fd);
                    close(fd);
                }
            } else {
                // A live guest may not open a new descriptor for this.
                failed = true;
            }
            if (failed) {
                length = 0;
                pinned = -1;
            }
        }
        (void)roSlices.refresh(live);
        return 0;
    }
};
inline LinkEdit linkEdit;

#ifdef HONGUO_DEBUG_FAULTS
struct Region { void *address; size_t length; };
inline Region metadata[16]{};
inline unsigned regions = 0;

inline long residentKiB(void *address, size_t length)
{
    const long page = sysconf(_SC_PAGESIZE);
    if (page < 1024 || length % page) return -1;
    unsigned char vec[2048];
    long count = 0;
    for (size_t i = 0; i < length;) {
        size_t pages = (length - i) / page;
        if (pages > sizeof vec) pages = sizeof vec;
        if (mincore(static_cast<char *>(address) + i, pages * page, vec)) return -1;
        for (size_t j = 0; j < pages; ++j) count += vec[j] & 1;
        i += pages * page;
    }
    return count * (page / 1024);
}

inline void trace(unsigned n)
{
    if (n != 32 && n != 60 && n != 80) return;
    for (unsigned i = 0; i < regions; ++i) {
        ILOG(kLoad, "host-cache metadata[%u] fork=%u residentKiB=%ld",
             i, n, residentKiB(metadata[i].address, metadata[i].length));
    }
}
#endif

// The large read-only LINKEDIT and metadata mappings are queried sparsely.
// Keep already-resident metadata available across sessions. Only request
// sparse readahead for future lookups on this large mapping.
inline void prepare(int fd, void *address, size_t length, uint64_t offset)
{
    if (length < (32u << 20) || offset > INT64_MAX || length > INT64_MAX - offset) return;
    (void)madvise(address, length, MADV_RANDOM);
    (void)posix_fadvise(fd, static_cast<off_t>(offset), static_cast<off_t>(length), POSIX_FADV_RANDOM);
#ifdef HONGUO_DEBUG_FAULTS
    if (::idroid::log_on(::idroid::Log::kLoad) && regions < sizeof metadata / sizeof metadata[0]) {
        ILOG(kLoad, "host-cache metadata[%u] sizeKiB=%zu residentKiB=%ld",
             regions, length / 1024, residentKiB(address, length));
        metadata[regions++] = {address, length};
    }
#endif
}

} // namespace honguo::cache_read
