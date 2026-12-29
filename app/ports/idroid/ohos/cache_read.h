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
    }

    // Only a verified pinned source may replace the mapping after startup.
    int refresh(bool live = false) const
    {
        if (!length || (live && pinned < 0)) return 0;
        if (pinned >= 0 && !cache_text::sameSource(pinned, device, inode, offset, length)) return 0;
        const int fd = pinned >= 0 ? pinned : cache_text::openSource(source.c_str(), device, inode, offset, length);
        if (fd < 0) return 0;
        void *at = mmap(reinterpret_cast<void *>(address), length, PROT_READ,
                        MAP_PRIVATE | MAP_FIXED, fd, static_cast<off_t>(offset));
        const int err = at == MAP_FAILED ? errno : 0;
        if (!err) (void)madvise(at, length, MADV_RANDOM);
        if (pinned < 0) close(fd);
        return err;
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
