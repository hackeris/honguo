// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdint>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace honguo {

// Called only for a private code segment in ikernel's reserved guest range.
// Stage the bytes with write access and publish after the loader's fixups.
inline void *stage_code(void *at, size_t span, size_t bytes, int fd, off_t offset)
{
    if (!bytes || bytes > span || offset < 0 || bytes > static_cast<uint64_t>(INT64_MAX - offset)) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | (at ? MAP_FIXED : 0);
    void *result = mmap(at, span, PROT_READ | PROT_WRITE, flags, -1, 0);
    if (result == MAP_FAILED) return result;
    size_t done = 0;
    while (done < bytes) {
        ssize_t count = pread(fd, static_cast<char *>(result) + done, bytes - done, offset + done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            const int error = count ? errno : EIO;
            if (at) mmap(at, span, PROT_NONE, flags | MAP_NORESERVE, -1, 0);
            else munmap(result, span);
            errno = error;
            return MAP_FAILED;
        }
        done += static_cast<size_t>(count);
    }
    return result;
}

inline int publish_code(void *at, size_t span, int prot)
{
    auto *start = static_cast<char *>(at);
    __builtin___clear_cache(start, start + span);
    return mprotect(at, span, prot);
}

// Mach-O frameworks outside the cache are mapped by guest dyld itself.
// Preserve the previous mapping on error, including during a short read.
// The caller has already validated the destination against the guest range.
inline void *map_private_text(void *at, size_t span, int fd, off_t offset, int prot,
                              void (*translate)(uint64_t, uint64_t), uint64_t &bytes)
{
    constexpr size_t page = 16384;
    const long hostPage = sysconf(_SC_PAGESIZE);
    if (!at || !span || span % page || hostPage <= 0 || offset < 0 || offset % hostPage) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (!(prot & PROT_EXEC) || (prot & PROT_WRITE)) {
        errno = EACCES;
        return MAP_FAILED;
    }
    struct stat st;
    if (fstat(fd, &st) < 0) return MAP_FAILED;
    if (!S_ISREG(st.st_mode) || offset >= st.st_size ||
        static_cast<uint64_t>(st.st_size - offset) <= span - page) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    bytes = static_cast<uint64_t>(st.st_size - offset);
    if (bytes > span) bytes = span;
    void *copy = stage_code(nullptr, span, bytes, fd, offset);
    if (copy == MAP_FAILED) return MAP_FAILED;
    translate(reinterpret_cast<uint64_t>(copy), bytes & ~3ull);
    if (publish_code(copy, span, prot) == 0 &&
        mremap(copy, span, span, MREMAP_MAYMOVE | MREMAP_FIXED, at) != MAP_FAILED) return at;
    const int error = errno;
    munmap(copy, span);
    errno = error;
    return MAP_FAILED;
}

} // namespace honguo
