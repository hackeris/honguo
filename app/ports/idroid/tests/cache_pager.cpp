// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_image.h"
#include <cassert>
#include <cstdio>
#include <sys/stat.h>
#include <sys/wait.h>

namespace data = honguo::cache_data;
namespace image = honguo::cache_image;
namespace pager = honguo::cache_pager;
using honguo::cache::field;

struct Mapping {
    uint64_t addr;
    size_t size;
    int init_prot;
};

template<typename T> static void put(void *p, T value)
{
    memcpy(p, &value, sizeof value);
}

static constexpr uintptr_t base = 0x290000000ull;
static constexpr size_t page = pager::page, chunk = pager::block;
static constexpr int rw = PROT_READ | PROT_WRITE;
static constexpr uint32_t readFault = 0x9000000f;
static constexpr Mapping maps[] = {
    {base, page + chunk, PROT_READ}, {base + page + chunk, chunk * 3, rw}
};
static constexpr size_t size = maps[0].size + maps[1].size;
static constexpr uintptr_t second = maps[1].addr;

static int fixture()
{
    int fd = memfd_create("cache-data-input", MFD_CLOEXEC);
    assert(fd >= 0 && !ftruncate(fd, page + size));
    auto *f = static_cast<uint8_t *>(mmap(nullptr, page + size, rw, MAP_SHARED, fd, 0));
    assert(f != MAP_FAILED);
    put<uint32_t>(f + 0x138, 0x200);
    put<uint32_t>(f + 0x13c, 2);
    for (unsigned i = 0; i != 2; ++i) {
        const auto &m = maps[i];
        uint8_t *record = f + 0x200 + i * 56;
        put<uint64_t>(record, m.addr);
        put<uint64_t>(record + 8, m.size);
        put<uint64_t>(record + 16, page + m.addr - base);
        put<uint64_t>(record + 24, 0x400 + i * 128);
        put<uint64_t>(record + 32, 128);
        auto *slide = f + 0x400 + i * 128;
        put<uint32_t>(slide, 5);
        put<uint32_t>(slide + 4, page);
        put<uint32_t>(slide + 8, m.size / page);
        put<uint64_t>(slide + 16, base);
        for (size_t j = 0; j < m.size / page; ++j)
            put<uint64_t>(f + page + m.addr - base + j * page, i * 100 + j + 1);
    }
    // Deliberately corrupt the final block. It must never become visible.
    put<uint64_t>(f + size, size + 1);
    assert(!munmap(f, page + size));
    return fd;
}

static void stage(pager::Producer &producer, int fd)
{
    for (const auto &m : maps) {
        const auto off = page + m.addr - base;
        void *at = mmap(reinterpret_cast<void *>(m.addr), m.size, m.init_prot,
                        MAP_FIXED_NOREPLACE | MAP_PRIVATE, fd, off);
        assert(at == reinterpret_cast<void *>(m.addr));
        assert(!producer.collect(fd, at, m.size, off, m.init_prot, base, size));
    }
}

static void restore()
{
    for (const auto &m : maps)
        assert(image::restore(m.addr, m.size, m.init_prot) == reinterpret_cast<void *>(m.addr));
}

static uint64_t &value(uintptr_t at)
{
    return *reinterpret_cast<uint64_t *>(at);
}

int main()
{
    const int fd = fixture();
    auto &producer = *new pager::Producer;
    stage(producer, fd);
    assert(!image::start(producer, maps, 2, 100, pthread_create));
    assert(!data::seen && data::count == 2); // normal boot, no shared statistics
    int backing = image::descriptor.load();
    assert(fcntl(backing, F_GET_SEALS) & F_SEAL_FUTURE_WRITE);
    uint64_t invalid = 7;
    assert(pwrite(backing, &invalid, sizeof invalid, base) == -1 && errno == EPERM);
    assert(mmap(nullptr, page, rw, MAP_SHARED, backing, base) == MAP_FAILED);
    restore();
    assert(!producer.queue->published && !producer.queue->failed);
    // Clean read-only region can be collapsed back to PROT_NONE and re-faulted
    // from the already-published Ready memfd block without re-publishing.
    assert(data::fault(SEGV_ACCERR, 1, base, readFault));
    assert(value(base) == base + 1);
    assert(producer.queue->published == 1);
    assert(data::refreshReadOnly(backing) == 1);
    assert(data::refreshReadOnly(backing) == 0);
    assert(data::fault(SEGV_ACCERR, 1, base, readFault));
    assert(value(base) == base + 1);
    assert(producer.queue->published == 1);
    // Toggling RW without writing keeps pages clean so refreshReadOnly still collapses.
    assert(data::protect(base, maps[0].size, rw));
    assert(data::fault(SEGV_ACCERR, 1, base + chunk, readFault));
    assert(value(base + chunk) == base + 5);
    assert(data::protect(base, maps[0].size, PROT_READ));
    assert(data::refreshReadOnly(backing) == 1);
    assert(data::fault(SEGV_ACCERR, 1, base + chunk, readFault));
    assert(value(base + chunk) == base + 5);
    // An actual write fault marks that page Dirty so refreshReadOnly preserves it.
    assert(data::protect(base, maps[0].size, rw));
    assert(data::fault(SEGV_ACCERR, 1, base + chunk, readFault | 64));
    value(base + chunk) = 777;
    assert(data::protect(base, maps[0].size, PROT_READ));
    assert(data::refreshReadOnly(backing) == 0);
    assert(value(base + chunk) == 777);
    assert(!data::fault(SEGV_ACCERR, 1, base + chunk, readFault | 64));
    assert(producer.queue->published == 2);
    pid_t children[4]{};
    int gate[2];
    assert(!pipe(gate));
    for (auto &child : children) {
        child = fork();
        assert(child >= 0);
        if (!child) {
            char c;
            close(gate[1]);
            assert(read(gate[0], &c, 1) == 1);
            assert(data::fault(SEGV_ACCERR, 1, second, readFault | 64));
            assert(value(second) == base + 101);
            value(second) = 222;
            assert(value(second) == 222);
            restore();
            assert(data::fault(SEGV_ACCERR, 1, second, readFault));
            assert(value(second) == base + 101);
            image::reset();
            _exit(0);
        }
    }
    close(gate[0]);
    assert(write(gate[1], "open", 4) == 4);
    close(gate[1]);
    for (const auto child : children) {
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    assert(producer.queue->published == 3);
    assert(data::fault(SEGV_ACCERR, 1, second, readFault));
    assert(value(second) == base + 101);
    data::forget(second + chunk, page);
    assert(!data::fault(SEGV_ACCERR, 1, second + chunk, readFault));
    assert(value(second + chunk) == base + 105);
    assert(!data::fault(SEGV_ACCERR, 1, second + chunk * 2, readFault));
    assert(producer.queue->failed == 1 && producer.queue->published == 4);
    assert(!pager::request(pager::slots));
    assert(!pager::request(99));
    assert(!pager::request(99));
    assert(producer.queue->failed == 2);
    image::reset();
    producer.stop();
    delete &producer;
    assert(!munmap(reinterpret_cast<void *>(base), size));

    // Unsupported host or thread creation failure must use the original
    // eager relocations, without publishing a half-initialized descriptor.
    uint64_t valid = 99;
    assert(pwrite(fd, &valid, sizeof valid, size) == sizeof valid);
    image::collecting = new pager::Producer;
    stage(*image::collecting, fd);
    int reason = 0;
    auto failThread = [](pthread_t *, const pthread_attr_t *, void *(*)(void *), void *) { return EAGAIN; };
    assert(!image::finish(maps, 2, 100, failThread, reason));
    assert(reason == EAGAIN && !image::ready() && !pager::client && !data::seen);
    assert(value(base) == base + 1 && value(second) == base + 101 && value(base + size - page) == base + 99);
    assert(!munmap(reinterpret_cast<void *>(base), size));
    close(fd);
    puts("cache pager: on-demand, private writes, concurrent children, malformed block and fallback OK");
}
