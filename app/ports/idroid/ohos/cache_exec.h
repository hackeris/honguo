// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "cache_text.h"
#include "index_window.h"

namespace honguo::cache_text {

// On a 4 KiB page host one leaf table covers 2 MiB. Short gaps between
// live pages rarely recover an entire table and cost a syscall per run.
// Rebuilding the same views for each short shell command also dominates
// load time. The second threshold counts newly translated 16 KiB pages.
// Both choices affect only optional reclamation, never guest admission.
inline constexpr size_t minColdRun = 2 << 20;
inline constexpr unsigned minNewPages = (1 << 20) / page;

// The first workq_open follows the initial dyld reads on the Pad.
// Claim at most once, only from the thread that installed this image.
// An ordinary fork cannot consume its parent's pending optimization.
class Startup {
    std::atomic<pid_t> owner{0};

public:
    void arm(pid_t tid) { owner.store(tid); }
    bool claim(pid_t tid) { return tid > 0 && owner.compare_exchange_strong(tid, 0); }
};
inline Startup startup;

// While the guest is running only inherited, pinned sources may be used.
// All callers hold the cache gate and verify the cache is clean.
// The parent's reads can leave a sparse page table in the child even
// after MADV_DONTNEED. Remap only verified immutable file-backed runs,
// keeping translated text, loader patches and guest changes intact.
inline int refreshCold(const char *path, dev_t device, ino_t inode, uint64_t offset,
                       uintptr_t start, size_t length, bool random, size_t minimum = minColdRun,
                       int pinned = -1)
{
    if (!eligible(start, length) || offset % page) return 0;
    const auto first = (start - base) / page;
    const auto end = first + length / page;
    if (length < minimum) return 0;
    if (pinned >= 0 && leader == getpid())
        packSources.remember(pinned, start, length, device, inode, offset);
    int fd = -1;
    for (auto i = first; i < end;) {
        if (!fileBacked(i)) { ++i; continue; }
        const auto lo = i++;
        while (i < end && fileBacked(i)) ++i;
        void *at = reinterpret_cast<void *>(base + lo * page);
        const size_t bytes = (i - lo) * page;
        if (bytes < minimum) continue;
        if (fd < 0) {
            if (pinned >= 0) {
                if (!sameSource(pinned, device, inode, offset, length)) return 0;
                fd = pinned;
            } else {
                fd = openSource(path, device, inode, offset, length);
                if (fd < 0) return 0; // the existing view may still be valid after unlink
            }
        }
        if (mmap(at, bytes, PROT_READ, MAP_PRIVATE | MAP_FIXED,
                 fd, static_cast<off_t>(offset + (lo - first) * page)) == MAP_FAILED) {
            int error = errno;
            if (pinned < 0) close(fd);
            return error;
        }
        if (random) (void)madvise(at, bytes, MADV_RANDOM);
    }
    if (pinned < 0 && fd >= 0) close(fd);
    return 0;
}

} // namespace honguo::cache_text
