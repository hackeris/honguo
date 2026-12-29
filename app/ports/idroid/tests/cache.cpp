// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_rebase.h"
#include "ohos/code_pages.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <fcntl.h>

template <class T> static void put(uint8_t *at, T value)
{
    memcpy(at, &value, sizeof value);
}

int main()
{
    using namespace honguo::cache;
    constexpr uint64_t base = 0x180000000;
    std::array<uint8_t, 16384> data{};
    std::array<uint8_t, 26> slide{};
    put<uint32_t>(&slide[0], 5);
    put<uint32_t>(&slide[4], 16384);
    put<uint32_t>(&slide[8], 1);
    put<uint64_t>(&slide[16], base);
    put<uint16_t>(&slide[24], 8);
    put<uint64_t>(&data[8], (1ULL << 52) | 0x1234);
    put<uint64_t>(&data[16], (0xa5ULL << 34) | 0x40);
    auto fix = [&] { return relocate(data.data(), data.size(), slide.data(), slide.size(), base, 0x4000); };
    assert(fix() == 0);
    assert(field<uint64_t>(&data[8]) == base + 0x1234);
    assert(field<uint64_t>(&data[16]) == ((0xa5ULL << 56) | (base + 0x40)));
    put<uint16_t>(&slide[24], 0xffff);
    assert(fix() == 0);
    put<uint16_t>(&slide[24], 16382);
    assert(fix() == ENOEXEC);
    put<uint16_t>(&slide[24], 0);
    put<uint64_t>(&data[0], 0x4000);
    assert(fix() == ENOEXEC);
    put<uint32_t>(&slide[8], 2);
    assert(fix() == ENOEXEC);
    assert(relocate(data.data(), data.size(), slide.data(), 0, base, 0x4000) == ENOEXEC);
    // Moving a fixup to scratch storage must preserve its final slot address.
    std::array<uint8_t, 2 * pageSize> whole{};
    std::array<uint8_t, 28> split{};
    memcpy(split.data(), slide.data(), slide.size());
    put<uint16_t>(&split[24], 0xffff);
    put<uint16_t>(&split[26], 48);
    const uint64_t authenticated = (1ULL << 63) | (1ULL << 50) | (5ULL << 34);
    put<uint64_t>(&whole[pageSize + 48], authenticated | (1ULL << 52) | 0x88);
    put<uint64_t>(&whole[pageSize + 56], authenticated | (1ULL << 51) | 0x120);
    memcpy(data.data(), whole.data() + pageSize, pageSize);
    assert(relocate(whole.data(), whole.size(), split.data(), split.size(), base, 0x4000) == 0);
    auto final = reinterpret_cast<uintptr_t>(whole.data()) + pageSize;
    assert(relocatePages(data.data(), final, 1, 1, split.data(), base, 0x4000) == 0);
    assert(!memcmp(data.data(), whole.data() + pageSize, pageSize));
    assert(relocatePages(data.data(), final, 2, 1, split.data(), base, 0x4000) == 0);
    assert(!memcmp(data.data(), whole.data() + pageSize, pageSize));
    void *page = mmap(reinterpret_cast<void *>(base), 16384, PROT_NONE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    assert(page == reinterpret_cast<void *>(base));
    int file = memfd_create("short-code", MFD_CLOEXEC);
    assert(file >= 0);
    assert(honguo::stage_code(page, 16384, 16385, file, 0) == MAP_FAILED && errno == EINVAL);
    assert(honguo::stage_code(page, 16384, 8, file, 0) == MAP_FAILED && errno == EIO);
    assert(write(file, "abcd", 4) == 4);
    assert(honguo::stage_code(page, 16384, 8, file, 0) == MAP_FAILED && errno == EIO);
    assert(honguo::stage_code(page, 16384, 4, file, 0) == page && !memcmp(page, "abcd", 4));
    close(file);
    munmap(page, 16384);
    puts("Cache v5: regular chains, page bounds and code loading errors OK");
}
