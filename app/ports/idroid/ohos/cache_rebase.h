// SPDX-License-Identifier: GPL-3.0-or-later
// Native arm64e relocations for the original macOS dyld shared cache.
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace honguo::cache {

// dyld_cache_format.h (slide info v5) and fixup-chains.h describe the on-disk ABI.
// Access on-disk fields using memcpy, including potentially unaligned pointers.
template <class T> inline T field(const uint8_t *bytes)
{
    T value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

inline int read_bytes(int fd, uint8_t *data, size_t length, uint64_t offset)
{
    while (length) {
        ssize_t count = pread(fd, data, length, static_cast<off_t>(offset));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return count ? errno : EIO;
        data += count;
        length -= count;
        offset += count;
    }
    return 0;
}

// Each private mapping has a fresh copy of the original chains. Resolve only
// targets inside the cache. Keep the firmware's instruction/data and address
// diversity choices and use the process's active hardware pointer authentication.
inline int relocate(uint8_t *mapping, size_t length, const uint8_t *slide, size_t size,
                    uint64_t base, uint64_t regionSize)
{
    constexpr uint32_t pageSize = 16384;
    if (size < 24 || field<uint32_t>(slide) != 5 || field<uint32_t>(slide + 4) != pageSize ||
        field<uint64_t>(slide + 16) != base || !base || regionSize > UINT64_MAX - base) return ENOEXEC;
    const auto pages = field<uint32_t>(slide + 8);
    if (pages > length / pageSize || pages > (size - 24) / 2) return ENOEXEC;
    if (!(getauxval(AT_HWCAP) & HWCAP_PACA)) return ENOTSUP;
    for (uint32_t page = 0; page < pages; ++page) {
        uint32_t offset = field<uint16_t>(slide + 24 + page * 2);
        if (offset == 0xffff) continue;
        for (;;) {
            if (offset > pageSize - 8) return ENOEXEC;
            auto *slot = mapping + static_cast<size_t>(page) * pageSize + offset;
            const uint64_t item = field<uint64_t>(slot);
            const uint64_t target = item & ((1ULL << 34) - 1);
            if (target >= regionSize) return ENOEXEC;
            uint64_t value = base + target;
            if (item >> 63) {
                const uint64_t diversity = (item >> 34) & 0xffff;
                const uint64_t discriminator = item & (1ULL << 50) ?
                    (reinterpret_cast<uintptr_t>(slot) & 0x0000ffffffffffffULL) | (diversity << 48) : diversity;
                if (item & (1ULL << 51))
                    asm(".arch_extension pauth\n pacda %0, %1" : "+r"(value) : "r"(discriminator));
                else
                    asm(".arch_extension pauth\n pacia %0, %1" : "+r"(value) : "r"(discriminator));
            } else {
                value |= ((item >> 34) & 0xff) << 56;
            }
            memcpy(slot, &value, sizeof value);
            const uint32_t stride = (item >> 52) & 0x7ff;
            if (!stride) break;
            offset += stride * 8;
        }
    }
    return 0;
}

inline int rebase(int fd, void *mapping, size_t length, uint64_t fileOffset, int protection,
                  uint64_t base, uint64_t regionSize)
{
    struct stat st{};
    if (fstat(fd, &st)) return errno;
    if (st.st_size < 0 || protection & PROT_EXEC) return ENOEXEC;
    const uint64_t fileSize = st.st_size;
    uint8_t table[8];
    if (int error = read_bytes(fd, table, sizeof table, 0x138)) return error;
    const auto offset = field<uint32_t>(table);
    const auto count = field<uint32_t>(table + 4);
    if (count > 1024 || offset > fileSize || count > (fileSize - offset) / 56) return ENOEXEC;
    for (uint32_t index = 0; index < count; ++index) {
        uint8_t record[56];
        if (int error = read_bytes(fd, record, sizeof record, uint64_t{offset} + index * 56)) return error;
        if (field<uint64_t>(record) != reinterpret_cast<uintptr_t>(mapping)) continue;
        if (field<uint64_t>(record + 8) != length || field<uint64_t>(record + 16) != fileOffset ||
            fileOffset > fileSize || length > fileSize - fileOffset) return ENOEXEC;
        const auto start = field<uint64_t>(record + 24);
        const auto size = field<uint64_t>(record + 32);
        if (!size) return 0;
        if (start > fileSize || size > fileSize - start || size > 16 * 1024 * 1024) return ENOEXEC;
        std::vector<uint8_t> slide(size);
        if (int error = read_bytes(fd, slide.data(), slide.size(), start)) return error;
        if (mprotect(mapping, length, PROT_READ | PROT_WRITE)) return errno;
        const int error = relocate(static_cast<uint8_t *>(mapping), length, slide.data(), slide.size(),
                                   base, regionSize);
        if (mprotect(mapping, length, protection)) return errno;
        return error;
    }
    return ENOEXEC;
}

} // namespace honguo::cache
