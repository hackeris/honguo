// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_image.h"
#include "ohos/cache_data.h"
#include <cassert>
#include <cstdio>
#include <sys/stat.h>
#include <sys/wait.h>

using namespace honguo::cache_image;

struct Mapping {
    uint64_t addr;
    size_t size;
    int init_prot;
};

static void testAccess()
{
    namespace data = honguo::cache_data;
    constexpr unsigned n = 9;
    constexpr uint32_t readFault = 0x9000000f, writeFault = readFault | 64;
    const int rw = PROT_READ | PROT_WRITE;
    auto *p = static_cast<uint8_t *>(mmap(nullptr, n * data::page, rw,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    assert(p != MAP_FAILED);
    const auto base = reinterpret_cast<uintptr_t>(p);
    if (base % data::page) {
        assert(!munmap(p, n * data::page));
        p = static_cast<uint8_t *>(mmap(reinterpret_cast<void *>(0x248000000ull), n * data::page,
            rw, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
        assert(p != MAP_FAILED);
    }
    const auto start = reinterpret_cast<uintptr_t>(p);
    Mapping maps[] = {{start, 5 * data::page, PROT_READ}, {start + 5 * data::page, 4 * data::page, rw}};
    p[0] = 52;
    assert(data::begin(maps, 2, true));
    for (const auto &m : maps) data::track(m.addr, m.size, m.init_prot);
    assert(!data::fault(SEGV_MAPERR, 1, start, readFault));
    assert(!data::fault(SEGV_ACCERR, start, start, readFault));
    assert(!data::fault(SEGV_ACCERR, 1, start, writeFault));
    assert(!data::fault(SEGV_ACCERR, 1, start - 1, readFault));
    assert(!data::protect(start, maps[0].size, PROT_EXEC));
    assert(!data::protect(start, maps[0].size, PROT_NONE));
    assert(!data::protect(start, data::page, rw));
    assert(data::protect(start, maps[0].size, rw));
    assert(data::protect(start, maps[0].size, PROT_READ));
    assert(!data::seen->pages[0] && !data::seen->faults);
    data::forget(start + data::page, data::page);
    assert(p[data::page] == 0);
    assert(!data::protect(start, maps[0].size, rw));
    assert(!data::fault(SEGV_ACCERR, 1, start + data::page, readFault));
    assert(data::fault(SEGV_ACCERR, 1, start, readFault) && p[0] == 52);
    assert(data::seen->changes == 1 && data::seen->pages[0] == 2 && data::seen->faults == 1);
    assert(data::fault(SEGV_ACCERR, 1, start, readFault) && data::seen->faults == 1);
    assert(!data::fault(SEGV_ACCERR, 1, start, writeFault));
    auto pid = fork();
    assert(pid >= 0);
    if (!pid) {
        assert(data::fault(SEGV_ACCERR, 1, maps[1].addr + 3, writeFault));
        p[5 * data::page] = 90;
        _exit(0);
    }
    int status;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(data::fault(SEGV_ACCERR, 1, maps[1].addr, readFault));
    assert(data::seen->pages[1] == 4 && data::seen->faults == 3 && p[5 * data::page] == 0);
    assert(data::protect(maps[1].addr, maps[1].size, PROT_READ));
    assert(!data::fault(SEGV_ACCERR, 1, maps[1].addr, writeFault));
    assert(data::protect(maps[1].addr, maps[1].size, rw));
    p[5 * data::page] = 27;
    assert(data::fault(SEGV_ACCERR, 1, start + 4 * data::page, readFault));
    assert(data::seen->pages[0] == 3);
    data::reset();
    assert(!munmap(p, n * data::page));
}

static void testRegionIndex()
{
    namespace data = honguo::cache_data;
    constexpr size_t page = data::page;
    constexpr int n = 256;
    Mapping maps[n];
    // Two pages followed by a hole, in reverse collection order.
    for (int i = 0; i < n; ++i)
        maps[i] = {(3 * (n - i) - 2) * page, 2 * page, PROT_READ};
    assert(data::begin(maps, n, false));
    for (const auto &m : maps) {
        auto *r = data::find(m.addr);
        assert(r && r->base == m.addr && data::find(m.addr + m.size - 1) == r);
        assert(!data::find(m.addr - 1) && !data::find(m.addr + m.size));
    }

    // Compare state changes against a full scan. Mark pages live so the
    // synthetic addresses never reach mprotect or the demand pager.
    const auto check = [&](uintptr_t start, size_t length) {
        memset(data::state, data::Live, n * 2);
        data::forget(start, length);
        for (int i = 0; i < n * 2; ++i) {
            const uintptr_t at = maps[i / 2].addr + (i % 2) * page;
            const bool overlaps = length && start < at + page && (at < start || at - start < length);
            assert(data::state[i] == (overlaps ? data::Off : data::Live));
        }
    };
    check(0, page);
    check(maps[0].addr, 0);
    check(UINTPTR_MAX - page, 2 * page);
    check(maps[7].addr + page, UINTPTR_MAX);
    for (const auto &m : maps) {
        check(m.addr - 1, 2);
        check(m.addr, m.size);
        check(m.addr + m.size, page);
        check(m.addr + page - 1, 7 * page + 2);
    }
    data::reset();
    assert(!data::find(page));
}

int main()
{
    namespace data = honguo::cache_data;
    constexpr size_t page = data::page;
    Mapping outOfOrder[] = {{8 * page, 2 * page, PROT_READ}, {page, 5 * page, PROT_READ}};
    assert(data::begin(outOfOrder, 2) && !data::seen);
    assert(!data::begin(outOfOrder, 2, true));
    assert(!data::find(0) && !data::find(7 * page) && !data::find(10 * page));
    assert(data::find(9 * page)->start == 0 && data::find(9 * page)->block == 0);
    assert(data::find(page)->start == 2 && data::find(page)->block == 1);
    data::reset();
    outOfOrder[0].addr = 5 * page;
    assert(!data::begin(outOfOrder, 2) && !data::seen && !data::find(page));
    testRegionIndex();
    testAccess();
    constexpr size_t size = 4 * 1024 * 1024 + 16384;
    const int rw = PROT_READ | PROT_WRITE;
    auto *p = static_cast<uint32_t *>(mmap(reinterpret_cast<void *>(0x260000000ull), size, rw,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    assert(p != MAP_FAILED);
    for (size_t i = 0; i < size / sizeof *p; ++i) p[i] = 37 + i;
    Mapping sample{reinterpret_cast<uint64_t>(p), size, rw};
    Mapping text{sample.addr, size, PROT_READ | PROT_EXEC};
    assert(prepare(&text, 1, 100) == EINVAL && !ready());
    Mapping tail{sample.addr, size - 1, rw};
    assert(prepare(&tail, 1, 100) == EINVAL && !ready());
    Mapping partial[] = {sample, text};
    assert(prepare(partial, 2, 100) == EINVAL && !ready());
    Mapping overlap[] = {sample, sample};
    assert(prepare(overlap, 2, 100) == EINVAL && !ready());
    for (size_t i = 0; i < size / sizeof *p; ++i) assert(p[i] == 37 + i);
    assert(!prepare(&sample, 1, 100) && ready());
    for (size_t i = 0; i < size / sizeof *p; ++i) assert(p[i] == 37 + i);
    assert(owns(descriptor.load()));
    assert(fcntl(descriptor.load(), F_GET_SEALS) & F_SEAL_WRITE);
    uint32_t value = 12;
    assert(pwrite(descriptor.load(), &value, sizeof value, sample.addr) < 0 && errno == EPERM);
    assert(restore(sample.addr, size, PROT_EXEC) == MAP_FAILED && errno == EINVAL);
    assert(restore(sample.addr, size, rw) == p && p[0] == 37);
    for (size_t i = 0; i < size / sizeof *p; ++i) assert(p[i] == 37 + i);
    p[0] = 41;
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        assert(p[0] == 41);
        assert(restore(sample.addr, size, rw) == p && p[0] == 37);
        p[0] = 99;
        reset();
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(ready() && p[0] == 41);
    assert(restore(sample.addr, size, rw) == p && p[0] == 37);
    reset();
    assert(!ready());
    memset(p, 0, size);
    p[4095] = 0x42;
    p[524288] = 0x99;
    assert(!prepare(&sample, 1, 100));
    struct stat file{};
    assert(!fstat(descriptor.load(), &file));
    assert(static_cast<uint64_t>(file.st_size) == sample.addr + size);
    assert(file.st_blocks * 512 < static_cast<off_t>(size / 4));
    for (size_t i = 0; i < size / sizeof *p; ++i)
        assert(p[i] == (i == 4095 ? 0x42u : (i == 524288 ? 0x99u : 0)));
    p[9000] = 1;
    assert(restore(sample.addr, size, rw) == p && p[9000] == 0 && p[4095] == 0x42);
    reset();
    assert(munmap(p, size) == 0);
    puts("cache data: sealed sparse image, chunk boundaries, fork isolation and exec reset OK");
}
