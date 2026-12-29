// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/thread_exit.h"
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <sys/mman.h>

constexpr size_t size = 256 * 1024;
static thread_local uint8_t *area;
static thread_local volatile sig_atomic_t seen;

static void onStack(int)
{
    uint8_t here;
    auto address = reinterpret_cast<uintptr_t>(&here);
    auto base = reinterpret_cast<uintptr_t>(area);
    seen = address >= base && address < base + size;
    honguo::thread_exit::finish();
}

static void *guest(void *)
{
    stack_t stack{};
    stack.ss_sp = area;
    stack.ss_size = size;
    assert(!sigaltstack(&stack, nullptr));
    raise(SIGUSR1);
    return area;
}

static void *worker(void *data)
{
    area = static_cast<uint8_t *>(data);
    assert(!honguo::thread_exit::run(guest, nullptr));
    assert(seen);
    stack_t state{};
    assert(!sigaltstack(nullptr, &state) && (state.ss_flags & SS_DISABLE));
    area[0] = 0x51;
    area[size - 1] = 0x71;
    return nullptr;
}

int main()
{
    struct sigaction action{};
    action.sa_handler = onStack;
    action.sa_flags = SA_ONSTACK;
    assert(!sigaction(SIGUSR1, &action, nullptr));
    for (int round = 0; round < 8; ++round) {
        pthread_t ids[4];
        auto *map = static_cast<uint8_t *>(mmap(nullptr, size * 4, PROT_READ | PROT_WRITE,
                                              MAP_ANONYMOUS | MAP_PRIVATE, -1, 0));
        assert(map != MAP_FAILED);
        for (int i = 0; i < 4; ++i) assert(!pthread_create(ids + i, nullptr, worker, map + i * size));
        for (int i = 0; i < 4; ++i) {
            assert(!pthread_join(ids[i], nullptr));
            assert(map[i * size] == 0x51 && map[(i + 1) * size - 1] == 0x71);
        }
        assert(!munmap(map, size * 4));
    }
    puts("OHOS alternate stack teardown passed");
}
