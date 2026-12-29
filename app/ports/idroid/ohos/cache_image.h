// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace honguo::cache_image {

// One template per ikernel boot. A guest exec is implemented in the same
// fork family, with the same cache layout and arm64e ABI. Never save these
// live relocations to storage or reuse them in another session.
inline bool enabled = false;
inline std::atomic<int> descriptor{-1};

inline void reset()
{
    const int old = descriptor.exchange(-1);
    if (old >= 0) close(old);
}

inline bool owns(int fd) { return fd >= 0 && descriptor.load() == fd; }
inline bool ready() { return descriptor.load() >= 0; }

inline int save(int fd, const void *bytes, uint64_t length, off_t offset)
{
    auto *p = static_cast<const uint8_t *>(bytes);
    while (length) {
        const ssize_t n = pwrite(fd, p, length, offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return n ? errno : EIO;
        p += n;
        offset += n;
        length -= n;
    }
    return 0;
}

// The supplied mappings have just been validated, mapped and relocated
// by the loader. They contain data only. Offsets are sparse so no address
// translation table or new fields in upstream WrMap are needed.
template<class Mapping> int prepare(const Mapping *maps, int count, int firstPrivate)
{
    if (count <= 0 || ready()) return EINVAL;
    int temp = static_cast<int>(syscall(SYS_memfd_create, "honguo-cache", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (temp < 0) return errno;
    int error = 0;
    for (int i = 0; i < count; ++i) {
        const auto &m = maps[i];
        if (!(m.init_prot & PROT_READ) || (m.init_prot & PROT_EXEC) || !m.size ||
            m.addr > INT64_MAX || m.size > INT64_MAX - m.addr) {
            error = EINVAL;
            break;
        }
        error = save(temp, reinterpret_cast<void *>(m.addr), m.size, static_cast<off_t>(m.addr));
        if (error) break;
    }
    const int seals = F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_WRITE | F_SEAL_SEAL;
    if (!error && fcntl(temp, F_ADD_SEALS, seals) < 0) error = errno;
    if (!error) {
        const int fd = fcntl(temp, F_DUPFD_CLOEXEC, firstPrivate);
        if (fd < 0) error = errno;
        else descriptor.store(fd);
    }
    close(temp);
    return error;
}

inline void *restore(uint64_t addr, size_t length, int protection)
{
    if (protection & PROT_EXEC) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    return mmap(reinterpret_cast<void *>(addr), length, protection, MAP_PRIVATE | MAP_FIXED,
                descriptor.load(), static_cast<off_t>(addr));
}

} // namespace honguo::cache_image
