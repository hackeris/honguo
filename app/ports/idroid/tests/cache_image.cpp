// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_image.h"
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

int main()
{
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
