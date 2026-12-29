// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_gate.h"
#include "ohos/cache_pending.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <pthread.h>
#include <sched.h>
#include <sys/wait.h>

using namespace honguo::cache;

static constexpr size_t count = 2 * 4096 + 3;
static Pending<count> work;
static std::array<unsigned, count> hits;
static Gate gate;
static unsigned guarded;
static std::atomic<unsigned> finished;
static constexpr unsigned workers = 6;

static void drain(unsigned budget)
{
    work.drain([&](size_t word, uint64_t &bits) {
        while (bits && budget) {
            size_t index = word * 64 + __builtin_ctzll(bits);
            assert(index < count);
            ++hits[index];
            bits &= bits - 1;
            --budget;
        }
        return budget != 0;
    });
}

static void *produce(void *id)
{
    const auto start = reinterpret_cast<uintptr_t>(id);
    for (size_t i = start; i < count; i += workers) {
        work.post(i);
        errno = EDOM;
        gate.lock();
        assert(errno == EDOM);
        ++guarded;
        gate.unlock();
        assert(errno == EDOM);
    }
    finished.fetch_add(1, std::memory_order_release);
    return nullptr;
}

int main()
{
    alarm(30);
    // Stop mid-word and between words. Duplicate requests coalesce.
    for (size_t index : {0, 1, 63, 64, 3000, 4095, 4096, 8194, 8195}) {
        work.post(index);
        work.post(index);
    }
    drain(1);
    assert(hits[0] && !hits[1]);
    drain(2);
    assert(hits[1] && hits[63] && !hits[64]);
    drain(count);
    for (size_t index : {0, 1, 63, 64, 3000, 4095, 4096, 8194}) assert(hits[index] == 1);
    hits.fill(0);

    gate.lock();
    pthread_t threads[workers];
    for (uintptr_t i = 0; i < workers; ++i)
        assert(!pthread_create(threads + i, nullptr, produce, reinterpret_cast<void *>(i)));
    // As in the launchd fork hooks, a child releases its private
    // copy without unblocking or consuming any waiters in the parent.
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        gate.unlock();
        gate.lock();
        gate.unlock();
        _exit(0);
    }
    gate.unlock();
    while (finished.load(std::memory_order_acquire) < workers) {
        drain(11);
        sched_yield();
    }
    for (auto thread : threads) assert(!pthread_join(thread, nullptr));
    drain(count);
    assert(guarded == count);
    for (auto hit : hits) assert(hit == 1);
    int status = -1;
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    puts("cache sync: sparse requests, bounded drain, concurrent writers and private fork gates OK");
}
