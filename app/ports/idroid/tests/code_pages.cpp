// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/code_pages.h"
#include <cassert>
#include <cstdio>

static void translate(uint64_t addr, uint64_t size)
{
    assert(size == 8);
    auto *code = reinterpret_cast<uint32_t *>(addr);
    assert(code[0] == 0x52800000);
    code[0] = 0x52800540; // mov w0, #42
}

int main()
{
    constexpr size_t page = 16384;
    constexpr int rx = PROT_READ | PROT_EXEC;
    int fd = memfd_create("test-library", MFD_CLOEXEC);
    const uint32_t code[] = {0x52800000, 0xd65f03c0}; // mov w0, #0 and ret
    assert(fd >= 0 && pwrite(fd, code, sizeof code, page) == sizeof code);
    void *addr = mmap(nullptr, 2 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(addr != MAP_FAILED);
    uint64_t bytes = 0;
    using honguo::map_private_text;
    assert(map_private_text(addr, page, fd, page, rx, translate, bytes) == addr);
    assert(bytes == sizeof code && static_cast<const char *>(addr)[page - 1] == 0);
    auto call = reinterpret_cast<int (*)()>(addr);
    assert(call() == 42);
    assert(map_private_text(addr, page, fd, page + 1, rx, translate, bytes) == MAP_FAILED && errno == EINVAL);
    assert(map_private_text(addr, page, fd, page, rx | PROT_WRITE, translate, bytes) == MAP_FAILED && errno == EACCES);
    assert(map_private_text(addr, page * 2, fd, page, rx, translate, bytes) == MAP_FAILED && errno == EINVAL);
    assert(map_private_text(addr, page, -1, page, rx, translate, bytes) == MAP_FAILED && errno == EBADF);
    uint32_t word = 0;
    assert(pread(fd, &word, sizeof word, page) == sizeof word && word == code[0]);
    close(fd);
    assert(call() == 42);
    assert(munmap(addr, 2 * page) == 0);
    puts("private library: translation, file tail, RX and failure rollback OK");
}
