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
#include "cache_data.h"

namespace honguo::cache_image {

// One template per ikernel boot. A guest exec is implemented in the same
// fork family, with the same cache layout and arm64e ABI. Never save these
// live relocations to storage or reuse them in another session.
inline bool enabled = false;
inline std::atomic<int> descriptor{-1};
inline cache_pager::Producer *collecting = nullptr;
inline bool attempted = false;
inline pid_t producerPid = -1;

inline void reset()
{
    cache_data::reset();
    if (cache_pager::client && producerPid != getpid())
        munmap(cache_pager::client, sizeof(cache_pager::Queue));
    cache_pager::client = nullptr;
    const int old = descriptor.exchange(-1);
    if (old >= 0) close(old);
}

inline bool owns(int fd) { return fd >= 0 && descriptor.load() == fd; }
inline bool ready() { return descriptor.load() >= 0; }

// Collect only the first session's unmodified, file-backed data mappings.
// Exec after a guest changes the cache layout uses the regular loader.
inline int stage(int fd, void *at, size_t length, uint64_t offset, int prot,
                 uint64_t base, uint64_t extent)
{
    if (enabled && !attempted && !collecting) collecting = new (std::nothrow) cache_pager::Producer;
    if (collecting) return collecting->collect(fd, at, length, offset, prot, base, extent);
    return cache::rebase(fd, at, length, offset, prot, base, extent);
}

template<class Mapping> int start(cache_pager::Producer &worker, const Mapping *maps, int count,
                                  int firstPrivate, cache_pager::Producer::Start spawn)
{
    if (worker.unavailable) return worker.unavailable;
    if (ready() || count < 1 || unsigned(count) != worker.count) return EINVAL;
    uint64_t end = 0;
    for (int i = 0; i < count; ++i) {
        const auto &m = maps[i];
        const auto &r = worker.ranges[i];
        if (m.addr != r.address || m.size != r.length || int(m.init_prot) != r.protection ||
            m.addr > INT64_MAX || m.size > INT64_MAX - m.addr) return EINVAL;
        for (int j = 0; j < i; ++j)
            if (m.addr < maps[j].addr + maps[j].size && maps[j].addr < m.addr + m.size) return EINVAL;
        if (end < m.addr + m.size) end = m.addr + m.size;
    }
    int temp = static_cast<int>(syscall(SYS_memfd_create, "honguo-data", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (temp < 0) return errno;
    const int fd = fcntl(temp, F_DUPFD_CLOEXEC, firstPrivate);
    int error = fd < 0 ? errno : 0;
    close(temp);
    if (error) return error;
    if (ftruncate(fd, static_cast<off_t>(end))) error = errno;
    if (!error && !cache_data::begin(maps, count)) error = ENOMEM;
    if (!error) error = worker.start(fd, spawn);
    if (error) {
        cache_data::reset();
        close(fd);
        return error;
    }
    producerPid = getpid();
    cache_pager::client = worker.queue;
    descriptor.store(fd);
    return 0;
}

// On unsupported hosts complete every deferred relocation before entering
// the normal sealed-image path. Guest mappings are still the original files.
template<class Mapping> int finish(const Mapping *maps, int count, int firstPrivate,
                                   cache_pager::Producer::Start spawn, int &reason)
{
    attempted = true;
    auto *worker = collecting;
    collecting = nullptr;
    reason = 0;
    if (!worker) return 0;
    reason = start(*worker, maps, count, firstPrivate, spawn);
    if (!reason) return 0;
    const int result = worker->fallback();
    delete worker;
    return result;
}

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
    if (cache_pager::client && ready()) return 0;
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
    return error;
}

inline void *restore(uint64_t addr, size_t length, int protection)
{
    if (protection & PROT_EXEC) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    const bool deferred = cache_pager::client != nullptr;
    void *mapped = mmap(reinterpret_cast<void *>(addr), length, deferred ? PROT_NONE : protection, MAP_PRIVATE | MAP_FIXED,
                         descriptor.load(), static_cast<off_t>(addr));
    if (mapped != MAP_FAILED && deferred && !cache_data::track(addr, length, protection, true)) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    return mapped;
}

} // namespace honguo::cache_image
