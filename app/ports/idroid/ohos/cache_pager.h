// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "cache_pending.h"
#include "cache_rebase.h"
#include <algorithm>
#include <atomic>
#include <climits>
#include <fcntl.h>
#include <linux/futex.h>
#include <linux/memfd.h>
#include <new>
#include <pthread.h>
#include <sys/syscall.h>
#include <time.h>

namespace honguo::cache_pager {

constexpr size_t page = cache::pageSize;
constexpr size_t group = 4;
constexpr size_t block = page * group;
constexpr size_t limit = (1u << 30) / page;
constexpr size_t maxRanges = 256;
constexpr size_t slots = limit / group + maxRanges;
static_assert(slots % 64 == 0);

// All requests are block numbers. No task can supply a pointer, an offset
// in a source file, fixups, or data to the producer.
enum Result : uint32_t { Empty, Ready, Failed };
struct Queue {
    std::atomic<uint32_t> bell{}, result[slots]{};
    cache::Pending<slots> pending;
    std::atomic<unsigned> published{}, failed{};
};
static_assert(sizeof(std::atomic<uint32_t>) == 4 && std::atomic<uint32_t>::is_always_lock_free);
static_assert(std::atomic<uint64_t>::is_always_lock_free);

inline Queue *client = nullptr;

inline void wake(std::atomic<uint32_t> &word, int n)
{
    syscall(SYS_futex, &word, FUTEX_WAKE, n, nullptr, nullptr, 0);
}

// Called from the synchronous data fault path. No heap, mutable C++
// containers, private process locks shared with the producer, or guest IPC.
inline bool request(size_t index)
{
    if (!client) return true;
    if (index >= slots) return false;
    auto &result = client->result[index];
    auto value = result.load(std::memory_order_acquire);
    if (value != Empty) return value == Ready;
    client->pending.post(index);
    client->bell.fetch_add(1, std::memory_order_release);
    wake(client->bell, 1);
    // The session owner can exit before a descendant. A dead producer
    // must never leave a signal handler asleep indefinitely.
    const timespec timeout{0, 500000000};
    for (unsigned attempt = 0; attempt < 10; ++attempt) {
        value = result.load(std::memory_order_acquire);
        if (value != Empty) return value == Ready;
        long rc = syscall(SYS_futex, &result, FUTEX_WAIT, Empty, &timeout, nullptr, 0);
        if (rc && errno != EAGAIN && errno != EINTR && errno != ETIMEDOUT) return false;
    }
    return result.load(std::memory_order_acquire) == Ready;
}

struct Source {
    uintptr_t address{};
    size_t length{}, start{};
    int protection{};
    uint64_t base{}, extent{};
    uint8_t *raw{}, *writer{};
    std::vector<uint8_t> slide;

    ~Source()
    {
        if (raw) munmap(raw, length);
        if (writer) munmap(writer, length);
    }

    int bind(int fd, off_t offset, bool writable)
    {
        void *p = mmap(nullptr, length, writable ? PROT_READ | PROT_WRITE : PROT_READ,
                       writable ? MAP_SHARED : MAP_PRIVATE, fd, offset);
        if (p == MAP_FAILED) return errno;
        if (madvise(p, length, MADV_DONTFORK)) {
            int error = errno;
            munmap(p, length);
            return error;
        }
        if (!writable) (void)madvise(p, length, MADV_RANDOM);
        (writable ? writer : raw) = static_cast<uint8_t *>(p);
        return 0;
    }
};

// Only the boot owner's host thread can populate the shared template.
// Both aliases are excluded from fork. Children inherit a descriptor sealed
// against new writers and can only change their private COW views.
struct Producer {
    Source ranges[maxRanges];
    unsigned count{};
    size_t next{};
    int unavailable{};
    Queue *queue{};
    pthread_t thread{};
    std::atomic<bool> stopping{};
    uint8_t output[block]{}, completed[slots]{};

    ~Producer()
    {
        if (queue) munmap(queue, sizeof(Queue));
    }

    int collect(int fd, void *mapping, size_t length, uint64_t offset, int protection,
                uint64_t base, uint64_t extent)
    {
        if (unavailable || count == maxRanges || !length || length > limit * page ||
            (reinterpret_cast<uintptr_t>(mapping) | length) % page ||
            (protection != PROT_READ && protection != (PROT_READ | PROT_WRITE)) ||
            (length + block - 1) / block > slots - next) {
            unavailable = EINVAL;
            return cache::rebase(fd, mapping, length, offset, protection, base, extent);
        }
        auto &r = ranges[count];
        if (int error = cache::readSlide(fd, mapping, length, offset, protection, base, extent, r.slide))
            return error;
        r.address = reinterpret_cast<uintptr_t>(mapping);
        r.length = length;
        r.start = next;
        r.protection = protection;
        r.base = base;
        r.extent = extent;
        next += (length + block - 1) / block;
        ++count;
        // The normal loader already mapped these bytes at the final address.
        // Keep that mapping intact until every prerequisite has succeeded.
        unavailable = r.bind(fd, static_cast<off_t>(offset), false);
        return 0;
    }

    int fallback()
    {
        for (unsigned i = 0; i < count; ++i) {
            auto &r = ranges[i];
            if (int error = cache::apply(reinterpret_cast<void *>(r.address), r.length, r.protection,
                                         r.base, r.extent, r.slide)) return error;
        }
        return 0;
    }

    bool publish(size_t index)
    {
        if (index >= next) return false;
        // Block offsets increase in collect() order even for subcaches
        // whose virtual addresses are out of order.
        const auto *after = std::upper_bound(ranges, ranges + count, index,
            [](size_t slot, const Source &r) { return slot < r.start; });
        if (after == ranges) return false;
        const auto &r = after[-1];
        const size_t offset = (index - r.start) * block;
        if (offset >= r.length) return false;
        const size_t n = r.length - offset < block ? r.length - offset : block;
        memcpy(output, r.raw + offset, n);
        // This alias is used just once per block. Release the producer's
        // file PTEs so clean source pages can be reclaimed immediately.
        (void)madvise(r.raw + offset, n, MADV_DONTNEED);
        if (!r.slide.empty() &&
            cache::relocatePages(output, r.address + offset, offset / page, n / page,
                                 r.slide.data(), r.base, r.extent)) return false;
        // Never publish a partially checked chain or expose the original
        // encoded pointers as a ready block.
        memcpy(r.writer + offset, output, n);
        return true;
    }

    static void *serve(void *arg)
    {
        auto &self = *static_cast<Producer *>(arg);
        auto &q = *self.queue;
        for (;;) {
            const auto seq = q.bell.load(std::memory_order_acquire);
            if (self.stopping.load(std::memory_order_acquire)) break;
            q.pending.drain([&](size_t w, uint64_t &bits) {
                while (bits) {
                    const size_t index = w * 64 + __builtin_ctzll(bits);
                    bits &= bits - 1;
                    auto &done = self.completed[index];
                    if (!done) {
                        done = self.publish(index) ? Ready : Failed;
                        (done == Ready ? q.published : q.failed).fetch_add(1, std::memory_order_relaxed);
                    }
                    q.result[index].store(done, std::memory_order_release);
                    wake(q.result[index], INT_MAX);
                }
                return true;
            });
            syscall(SYS_futex, &q.bell, FUTEX_WAIT, seq, nullptr, nullptr, 0);
        }
        return nullptr;
    }

    using Start = int (*)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);

    int start(int fd, Start spawn)
    {
        if (unavailable || !count || !spawn) return unavailable ? unavailable : EINVAL;
        void *q = mmap(nullptr, sizeof(Queue), PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_SHARED, -1, 0);
        if (q == MAP_FAILED) return errno;
        queue = new (q) Queue{};
        for (unsigned i = 0; i < count; ++i) {
            auto &r = ranges[i];
            if (int error = r.bind(fd, static_cast<off_t>(r.address), true)) return error;
        }
        constexpr int seals = F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_FUTURE_WRITE | F_SEAL_SEAL;
        if (fcntl(fd, F_ADD_SEALS, seals) < 0) return errno;
        if (fcntl(fd, F_GET_SEALS) != seals) return ENOTSUP;
        return spawn(&thread, nullptr, serve, this);
    }

    // Only for an owner which knows all clients have finished. A normal
    // desktop owns this worker until the supervisor ends the boot family.
    void stop()
    {
        stopping.store(true, std::memory_order_release);
        queue->bell.fetch_add(1, std::memory_order_release);
        wake(queue->bell, 1);
        pthread_join(thread, nullptr);
    }
};

} // namespace honguo::cache_pager
