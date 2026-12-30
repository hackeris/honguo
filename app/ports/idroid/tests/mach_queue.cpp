// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/mach_queue.h"
#include "shm_link.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <thread>

using namespace honguo::mach;

namespace {
constexpr auto key = queueKey(491, 15);
static_assert(key != queueKey(492, 15) && key != queueKey(491, 16));
static_assert(queueKey(65535, UINT32_MAX) != queueKey(65535, 0));
static_assert((key & 1) == 1);
static_assert((queueKey(1, 0) & 1) == 1);

struct Msg {
    Msg* next = nullptr;
    uint64_t owner = key;
};
struct Queue {
    Msg* head = nullptr;
    Msg* tail = nullptr;
    uint32_t count = 0;
};

void checkBlockLink()
{
    using idroid::shm::BlockLink;
    BlockLink link{};
    alignas(32) BlockLink successor{};
    assert(link.load() == 0);
    assert(link.bind_queue(key));
    assert(!link.reserve_free() && !link.bind_queue(key));
    assert(!link.unbind_queue(queueKey(491, 16)));
    assert(link.load() == key && !BlockLink::is_free(link.load()));
    assert(link.unbind_queue(key) && link.reserve_free());
    assert(!link.bind_queue(key) && !link.reserve_free());
    link.publish_free(&successor, true);
    const auto freeLink = link.load();
    assert(BlockLink::is_free(freeLink) && BlockLink::punched(freeLink));
    assert(BlockLink::next(freeLink) == reinterpret_cast<uintptr_t>(&successor));
    link.detach_free();
    assert(link.load() == 0);

    for (unsigned i = 0; i < 100; ++i) {
        bool queued = false;
        std::thread publisher([&] { queued = link.bind_queue(key); });
        const bool reserved = link.reserve_free();
        publisher.join();
        assert(queued != reserved);
        if (queued) {
            assert(link.load() == key);
            assert(link.unbind_queue(key));
        } else {
            assert(BlockLink::is_free(link.load()) && BlockLink::next(link.load()) == 0);
            link.detach_free();
        }
    }
}
}

int main()
{
    checkBlockLink();
    std::array<Msg, 129> nodes;
    auto chain = [&](uint32_t n) {
        for (uint32_t i = 0; i < n; ++i) nodes[i] = {i + 1 == n ? nullptr : &nodes[i + 1], key};
        return Queue{n ? nodes.data() : nullptr, n ? &nodes[n - 1] : nullptr, n};
    };
    unsigned probes = 0;
    auto valid = [&](const Msg* m) {
        ++probes;
        const auto offset = reinterpret_cast<uintptr_t>(m) - reinterpret_cast<uintptr_t>(nodes.data());
        return offset < sizeof nodes && offset % sizeof(Msg) == 0 && m->owner == key;
    };
    auto intact = [&](Queue& q, uint32_t n) {
        assert(q.count == n && q.head == (n ? nodes.data() : nullptr));
        assert(q.tail == (n ? &nodes[n - 1] : nullptr));
        for (uint32_t i = 0; i < n; ++i) assert(nodes[i].next == (i + 1 == n ? nullptr : &nodes[i + 1]));
        assert(checkQueue(q, valid, true) == QueueChange::None);
    };
    for (uint32_t n = 0; n <= nodes.size(); ++n) {
        Queue q = chain(n);
        probes = 0;
        assert(checkQueue(q, valid, false) == QueueChange::None);
        assert(probes <= 3);
        intact(q, n);
        q.tail = nullptr;
        q.count = UINT32_MAX;
        assert(checkQueue(q, valid, false) == QueueChange::Recounted);
        intact(q, n);
        for (uint32_t i = 0; i < n; ++i) {
            // Self-link and loops that start after an intact prefix.
            q.tail->next = &nodes[i];
            assert(checkQueue(q, valid, false) == QueueChange::Truncated);
            intact(q, n);
        }
    }
    Msg* broken = reinterpret_cast<Msg*>(uintptr_t{0x106600001000}); // observed queue head, Pad
    Queue q{broken, broken, 1};
    assert(checkQueue(q, valid, false) == QueueChange::Truncated);
    intact(q, 0);
    q = chain(3);
    q.head->next = broken;
    assert(checkQueue(q, valid, false) == QueueChange::Truncated);
    intact(q, 1);
    q = chain(3);
    q.tail = broken;
    assert(checkQueue(q, valid, false) == QueueChange::Recounted);
    intact(q, 3);
    for (uint64_t other : std::array<uint64_t, 3>{0, queueKey(492, 15), queueKey(491, 16)}) {
        q = chain(6);
        nodes[3].owner = other;
        assert(checkQueue(q, valid, true) == QueueChange::Truncated);
        intact(q, 3);
        // Never clear or follow the link of an unrelated node.
        assert(nodes[3].owner == other && nodes[3].next == &nodes[4]);
    }
    std::puts("Mach queues: FIFO, interrupted updates, bad links, cycles, reuse and block ownership OK");
}
