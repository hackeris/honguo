// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifdef HONGUO_DEBUG_FAULTS
#include "cache_data.h"
#endif

namespace honguo::cache_image {

// One template per ikernel boot. A guest exec is implemented in the same
// fork family, with the same cache layout and arm64e ABI. Never save these
// live relocations to storage or reuse them in another session.
inline bool enabled = false;
inline std::atomic<int> descriptor{-1};

inline void reset()
{
#ifdef HONGUO_DEBUG_FAULTS
    cache_data::reset();
#endif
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

// Commit each chunk to the new mapping before copying the next one.
// The old, already relocated private pages can then be freed immediately.
// No guest can run during this pass. A later error still leaves every
// successfully replaced chunk private and byte-identical to its input.
inline int transfer(int fd, uint64_t addr, uint64_t length, int protection)
{
    constexpr uint64_t chunk = 2 * 1024 * 1024;
    static constexpr uint8_t zero[4096]{};
    while (length) {
        const uint64_t size = length < chunk ? length : chunk;
        void *at = reinterpret_cast<void *>(addr);
        // The template was sized once, with holes. Coalesce runs of nonzero
        // blocks so BSS does not become resident just to save a copy of it.
        uint64_t run = 0;
        for (uint64_t i = 0; i <= size; i += sizeof zero) {
            if (i != size && memcmp(reinterpret_cast<void *>(addr + i), zero, sizeof zero)) continue;
            if (run < i) {
                const int error = save(fd, reinterpret_cast<void *>(addr + run), i - run,
                                       static_cast<off_t>(addr + run));
                if (error) return error;
            }
            run = i + sizeof zero;
        }
        if (mmap(at, size, protection, MAP_PRIVATE | MAP_FIXED, fd, static_cast<off_t>(addr)) == MAP_FAILED)
            return errno;
        addr += size;
        length -= size;
    }
    return 0;
}

// The supplied mappings have just been validated, mapped and relocated
// by the loader. They contain data only. Offsets are sparse so no address
// translation table or new fields in upstream WrMap are needed.
template<class Mapping> int prepare(const Mapping *maps, int count, int firstPrivate)
{
    if (count <= 0 || ready()) return EINVAL;
    uint64_t end = 0;
    for (int i = 0; i < count; ++i) {
        const auto &m = maps[i];
        if (!(m.init_prot & PROT_READ) || (m.init_prot & PROT_EXEC) || !m.size ||
            (m.addr | m.size) % 16384 ||
            m.addr > INT64_MAX || m.size > INT64_MAX - m.addr) return EINVAL;
        for (int j = 0; j < i; ++j)
            if (m.addr < maps[j].addr + maps[j].size && maps[j].addr < m.addr + m.size) return EINVAL;
        if (end < m.addr + m.size) end = m.addr + m.size;
    }
    int temp = static_cast<int>(syscall(SYS_memfd_create, "honguo-cache", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (temp < 0) return errno;
    int error = ftruncate(temp, static_cast<off_t>(end)) ? errno : 0;
    for (int i = 0; !error && i < count; ++i) {
        const auto &m = maps[i];
        error = transfer(temp, m.addr, m.size, m.init_prot & (PROT_READ | PROT_WRITE));
    }
    const int seals = F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_WRITE | F_SEAL_SEAL;
    if (!error && fcntl(temp, F_ADD_SEALS, seals) < 0) error = errno;
    if (!error) {
        const int fd = fcntl(temp, F_DUPFD_CLOEXEC, firstPrivate);
        if (fd < 0) error = errno;
        else descriptor.store(fd);
    }
    close(temp);
#ifdef HONGUO_DEBUG_FAULTS
    if (!error && enabled) cache_data::begin(maps, count);
#endif
    return error;
}

inline void *restore(uint64_t addr, size_t length, int protection)
{
    if (protection & PROT_EXEC) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    void *mapped = mmap(reinterpret_cast<void *>(addr), length, protection, MAP_PRIVATE | MAP_FIXED,
                         descriptor.load(), static_cast<off_t>(addr));
#ifdef HONGUO_DEBUG_FAULTS
    if (mapped != MAP_FAILED) cache_data::track(addr, length, protection);
#endif
    return mapped;
}

} // namespace honguo::cache_image
