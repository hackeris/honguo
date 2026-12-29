// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_text.h"
#include <cassert>
#include <cstdio>
#include <pthread.h>

using namespace honguo::cache_text;

static void *fetch(void *)
{
    assert(fault(SEGV_ACCERR, base, base));
    return nullptr;
}

int main()
{
    reset();
    assert(!eligible(base - page, page) && !eligible(base + extent, page));
    assert(!eligible(base, UINT64_MAX) && !eligible(base + 1, page));
    assert(!track(base, page - 1) && !track(base, 0));
    auto *memory = static_cast<uint32_t *>(mmap(reinterpret_cast<void *>(base), 2 * page,
        PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    assert(memory == reinterpret_cast<uint32_t *>(base));
    // Test guest: mov w0,#42; ret.
    memory[0] = 0x52800540;
    memory[1] = 0xd65f03c0;
    assert(mprotect(memory, 2 * page, PROT_READ) == 0);
    assert(!fault(SEGV_ACCERR, base, base));
    assert(track(base, 2 * page));
    assert(!fault(SEGV_MAPERR, base, base) && !fault(SEGV_ACCERR, base, base + page));
    assert(!fault(SEGV_ACCERR, base + 1, base + 1));
    assert(!fault(SEGV_ACCERR, base + 2 * page, base + 2 * page));
    pthread_t threads[4];
    for (auto &thread : threads) assert(pthread_create(&thread, nullptr, fetch, nullptr) == 0);
    for (auto thread : threads) assert(pthread_join(thread, nullptr) == 0);
    assert(pages[0] == Live && pages[1] == Cold);
    release_reads(base, page * 2);
    auto call = reinterpret_cast<int (*)()>(memory);
    assert(call() == 42);
    forget(base - 1, 2);
    assert(!fault(SEGV_ACCERR, base, base) && pages[1] == Cold);
    forget(base + page, UINT64_MAX);
    assert(!fault(SEGV_ACCERR, base + page, base + page));
    assert(munmap(memory, page * 2) == 0);
    puts("cache text: first fetch, concurrent publication and revocation OK");
}
