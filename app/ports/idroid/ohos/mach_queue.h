// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace honguo::mach {

// Port ids are 16-bit indexes. The low bit distinguishes owners from
// naturally aligned free list links, even on the first use of a port.
constexpr uint64_t queueKey(uint32_t id, uint32_t gen)
{
    return (uint64_t{gen} << 32) | (uint64_t{id} << 1) | 1;
}

enum class QueueChange { None, Recounted, Truncated };

// The IPC lock is shared by all processes. Its owner can die between
// publishing a link and updating tail/count. The chain starting at head is
// the source of truth (as in upstream destroy_queue). Never free, follow or
// copy out a detached or unrecognisable node. An unreachable suffix may
// retain storage and rights until the session ends.
template<class Queue, class Valid>
QueueChange checkQueue(Queue& q, Valid valid, bool walk)
{
    if (!q.head && !q.tail && !q.count) return QueueChange::None;
    if (!walk && q.count && valid(q.head)) {
        if (q.count == 1 && q.head == q.tail && !q.head->next) return QueueChange::None;
        if (q.count > 1 && q.head != q.tail && valid(q.tail) && !q.tail->next &&
            q.head->next != q.head && valid(q.head->next)) return QueueChange::None;
    }

    // Either a consumer needs to traverse this list, or the endpoints
    // disagree. Keep the inspected prefix in FIFO order, once per node,
    // without allocating or marking live nodes under the IPC lock.
    auto* slow = q.head;
    auto* cur = q.head;
    auto* last = decltype(q.head){};
    uint32_t count = 0;
    bool cut = false;
    while (cur) {
        if (!valid(cur)) {
            if (last) last->next = nullptr;
            else q.head = nullptr;
            cut = true;
            break;
        }
        last = cur;
        cur = cur->next;
        if ((++count & 1) || !cur) continue;
        slow = slow->next;
        if (cur != slow) continue;

        // Floyd's meeting point. Locate the first repeated node, then
        // sever only the edge back to it. The finite list can be counted.
        auto* entry = q.head;
        while (entry != slow) {
            entry = entry->next;
            slow = slow->next;
        }
        auto* end = entry;
        while (end->next != entry) end = end->next;
        end->next = nullptr;
        cut = true;
        last = nullptr;
        cur = slow = q.head;
        count = 0;
    }
    if (!cut && q.tail == last && q.count == count) return QueueChange::None;
    q.tail = last;
    q.count = count;
    return cut ? QueueChange::Truncated : QueueChange::Recounted;
}

} // namespace honguo::mach
