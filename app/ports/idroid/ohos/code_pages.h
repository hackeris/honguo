// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdint>
#include <sys/mman.h>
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
    void *result = mmap(at, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (result == MAP_FAILED) return result;
    size_t done = 0;
    while (done < bytes) {
        ssize_t count = pread(fd, static_cast<char *>(result) + done, bytes - done, offset + done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            const int error = count ? errno : EIO;
            mmap(at, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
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

} // namespace honguo
