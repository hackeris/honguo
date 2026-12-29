// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace honguo::cache_text {

inline bool sameSource(int fd, dev_t device, ino_t inode, uint64_t offset, size_t length)
{
    struct stat st{};
    return !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_dev == device && st.st_ino == inode &&
        st.st_size >= 0 && offset <= uint64_t(st.st_size) && length <= uint64_t(st.st_size) - offset;
}

inline int openSource(const char *path, dev_t device, ino_t inode, uint64_t offset, size_t length)
{
    const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    if (sameSource(fd, device, inode, offset, length)) return fd;
    close(fd);
    return -1;
}

// Scattered reads from the permanent guest mapping would leave its page
// tables in every child. Use a short-lived private, non-executable view
// of the same subcache for index validation before applying any overlays.
struct IndexWindow {
    void *alias = MAP_FAILED;
    uintptr_t base = 0;
    size_t size = 0;
    int source = -1;
    off_t fileOffset = 0;

    IndexWindow() = default;
    IndexWindow(const IndexWindow &) = delete;
    IndexWindow &operator=(const IndexWindow &) = delete;
    ~IndexWindow()
    {
        if (alias != MAP_FAILED) munmap(alias, size);
        if (source >= 0) {
            // Only the range just inspected. The kernel can discard
            // unmapped clean pages now, before launchd forks services.
            (void)posix_fadvise(source, fileOffset, size, POSIX_FADV_DONTNEED);
            close(source);
        }
    }

    void inspect(const char *path, dev_t device, ino_t inode, uint64_t offset, uintptr_t lo, size_t length,
                 bool releaseAfter = false)
    {
        if (alias != MAP_FAILED || !length || length > UINTPTR_MAX - lo || (lo | length) % 4) return;
        const int fd = openSource(path, device, inode, offset, length);
        if (fd < 0) return;
        base = lo;
        size = length;
        alias = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, static_cast<off_t>(offset));
        if (alias != MAP_FAILED && releaseAfter) {
            source = fd;
            fileOffset = static_cast<off_t>(offset);
            return;
        }
        close(fd);
    }

    // The loader has already checked that the PC is a complete aligned
    // instruction in this guest mapping. Fall back to that mapping if the
    // original file could not be reopened or its identity changed.
    uint32_t word(uintptr_t pc) const
    {
        if (alias != MAP_FAILED && pc - base <= size - 4)
            return static_cast<const uint32_t *>(alias)[(pc - base) / 4];
        return *reinterpret_cast<const uint32_t *>(pc);
    }
};

} // namespace honguo::cache_text
