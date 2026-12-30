// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <new>
#include <sys/socket.h>

namespace honguo::socket_flags {

// On the Pad F_SETFL accepts iDroid's O_NOATIME bit on Internet sockets,
// but rejects it on local streams and datagrams, even before bind. The
// socket cookie stays with the open socket across dup, fork and SCM_RIGHTS.
// Neither the descriptor number nor a reusable path identifies that object.
inline bool cookie(int fd, uint64_t& id)
{
    socklen_t size = sizeof(id);
    return getsockopt(fd, SOL_SOCKET, SO_COOKIE, &id, &size) == 0 && size == sizeof(id) && id;
}

struct Flags {
    // Writers hold iDroid's process-shared status lock. Readers never take
    // that lock over I/O. A close need not be the last one, and rights may
    // still be in transit. Retain sparse groups of bits until session end.
    // A closed socket's cookie cannot identify a newly opened socket.
    static constexpr size_t words = 32;
    static constexpr size_t groups = 256;
    static constexpr size_t bits = words * 64;
    struct Page {
        uint64_t group;
        Page* next;
        std::atomic<uint64_t> values[words]{};
    };

    using Allocate = void* (*)(size_t);
    explicit Flags(Allocate alloc) : allocate(alloc) {}
    Allocate allocate;
    std::atomic<Page*> heads[groups]{};
    std::atomic<bool> active{};

    bool test(uint64_t id) const
    {
        const uint64_t group = id / bits;
        auto* p = heads[group % groups].load(std::memory_order_acquire);
        for (; p; p = p->next) {
            if (p->group == group)
                return (p->values[(id / 64) % words].load(std::memory_order_acquire) >> (id % 64)) & 1;
        }
        return false;
    }

    void assign(uint64_t id, bool on)
    {
        const uint64_t group = id / bits;
        auto& head = heads[group % groups];
        auto* first = head.load(std::memory_order_relaxed);
        auto* p = first;
        while (p && p->group != group) p = p->next;
        if (!p) {
            if (!on) return;
            p = new (allocate(sizeof(Page))) Page{group, first, {}};
            head.store(p, std::memory_order_release);
        }
        auto& value = p->values[(id / 64) % words];
        const auto mask = uint64_t{1} << (id % 64);
        if (on) {
            value.fetch_or(mask, std::memory_order_release);
            active.store(true, std::memory_order_release);
        } else {
            value.fetch_and(~mask, std::memory_order_release);
        }
    }
};

inline Flags* shared = nullptr;
inline Flags* closed = nullptr;

inline void init(Flags::Allocate allocate)
{
    shared = new (allocate(sizeof(Flags))) Flags(allocate);
    closed = new (allocate(sizeof(Flags))) Flags(allocate);
}

inline bool lookup(int fd, const Flags* state)
{
    if (!state || !state->active.load(std::memory_order_acquire)) return false;
    const int saved = errno;
    uint64_t id;
    const bool found = cookie(fd, id) && state->test(id);
    errno = saved;
    return found;
}

inline bool suppressed(int fd, int status)
{
    return status >= 0 && ((status & O_NOATIME) || lookup(fd, shared));
}

// Call with the status lock held, for an explicit SO_NOSIGPIPE or
// F_SETNOSIGPIPE change. Normal F_SETFL doesn't touch the shadow bit.
template<typename Set>
int update(int fd, int flags, Set set)
{
    const bool on = flags & O_NOATIME;
    const int result = set(fd, flags);
    if (!shared) return result;
    if (result == 0) {
        if (!on && shared->active.load(std::memory_order_acquire)) {
            const int saved = errno;
            uint64_t id;
            if (cookie(fd, id)) shared->assign(id, false);
            errno = saved;
        }
        return 0;
    }
    if (!on || errno != EINVAL) return result;

    uint64_t id;
    int domain = 0;
    socklen_t len = sizeof(domain);
    if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &len) || domain != AF_UNIX || !cookie(fd, id)) {
        errno = EINVAL;
        return -1;
    }
    if (set(fd, flags & ~O_NOATIME) < 0) return -1;
    shared->assign(id, true);
    return 0;
}

inline int update(int fd, int flags)
{
    return update(fd, flags, [](int s, int f) { return fcntl(s, F_SETFL, f); });
}

} // namespace honguo::socket_flags
