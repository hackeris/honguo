// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "cache_text.h"
#include "index_window.h"

namespace honguo::cache_text {

// Called only during single-threaded exec, with a clean, reusable cache.
// The parent's reads can leave a sparse page table in the child even
// after MADV_DONTNEED. Remap only verified immutable file-backed runs,
// keeping translated text, loader patches and guest changes intact.
inline int refreshCold(const char *path, dev_t device, ino_t inode, uint64_t offset,
                       uintptr_t start, size_t length, bool random)
{
    if (!eligible(start, length) || offset % page) return 0;
    const auto first = (start - base) / page;
    const auto end = first + length / page;
    if (!memchr(pages + first, Cold, end - first)) return 0;
    const int fd = openSource(path, device, inode, offset, length);
    if (fd < 0) return 0; // the existing view may still be valid after unlink
    for (auto i = first; i < end;) {
        if (pages[i] != Cold) { ++i; continue; }
        const auto lo = i++;
        while (i < end && pages[i] == Cold) ++i;
        void *at = reinterpret_cast<void *>(base + lo * page);
        size_t bytes = (i - lo) * page;
        if (mmap(at, bytes, PROT_READ, MAP_PRIVATE | MAP_FIXED,
                 fd, static_cast<off_t>(offset + (lo - first) * page)) == MAP_FAILED) {
            int error = errno;
            close(fd);
            return error;
        }
        if (random) (void)madvise(at, bytes, MADV_RANDOM);
    }
    close(fd);
    return 0;
}

} // namespace honguo::cache_text
