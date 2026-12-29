// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "memory_limits.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace honguo::pressure {

// The tablet can fail order-zero allocations during fork while reporting
// several GiB of MemAvailable. Track the immediately free pool separately.
// All counters are system-wide KiB; summing child RSS would count shared
// caches once for every service.
struct Memory {
    uint64_t total{}, free{}, available{}, tables{}, kernel{}, shmem{}, gpu{}, cma{}, anon{};
};

struct Monitor {
    MemoryLimits limits{};
    uint64_t initialTables = 0;

    // Preserve the baseline across live changes. A low MemFree reading
    // alone often reflects clean, evictable cache. Require two corroborating
    // indicators unless MemAvailable itself is critically low.
    const char *reason(const Memory &mem)
    {
        if (!initialTables) initialTables = mem.tables;
        const auto growth = mem.tables > initialTables ? mem.tables - initialTables : 0;
        constexpr uint64_t mib = 1024;
        if (limits.minAvailableMiB && mem.available < limits.minAvailableMiB * mib)
            return "memory-available";
        const bool scarce = limits.minFreeMiB && mem.free < limits.minFreeMiB * mib;
        const bool large = limits.maxPageTablesMiB && mem.tables >= limits.maxPageTablesMiB * mib;
        const bool growing = limits.maxPageTableGrowthMiB && growth >= limits.maxPageTableGrowthMiB * mib;
        if (large && growing) return "memory-tables-growth";
        if (scarce && large) return "memory-free-tables";
        if (scarce && growing) return "memory-free-growth";
        return nullptr;
    }
};

inline bool parse(const char *data, Memory &memory)
{
    memory = {};
    unsigned present = 0;
    while (*data) {
        const char *end = strchr(data, '\n');
        if (!end) break;
        const char *start = data;
        data = end + 1;
        const char *p = static_cast<const char *>(memchr(start, ':', end - start));
        if (!p) continue;
        auto matches = [start, p](const char *key) {
            const auto n = static_cast<size_t>(p - start);
            return strlen(key) == n && !memcmp(start, key, n);
        };
        uint64_t *field = nullptr;
        if (matches("MemTotal")) field = &memory.total;
        else if (matches("MemFree")) field = &memory.free;
        else if (matches("MemAvailable")) field = &memory.available;
        else if (matches("PageTables")) field = &memory.tables;
        else if (matches("SUnreclaim")) field = &memory.kernel;
        else if (matches("Shmem")) field = &memory.shmem;
        else if (matches("GpuTotalUsed")) field = &memory.gpu;
        else if (matches("CmaFree")) field = &memory.cma;
        else if (matches("AnonPages")) field = &memory.anon;
        else continue;
        ++p;
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        if (p == end || *p < '0' || *p > '9') return false;
        uint64_t value = 0;
        while (p < end && *p >= '0' && *p <= '9') {
            const unsigned digit = *p++ - '0';
            if (value > (UINT64_MAX - digit) / 10) return false;
            value = value * 10 + digit;
        }
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        if (end - p != 2 || memcmp(p, "kB", 2)) return false;
        *field = value;
        if (field == &memory.total) present |= 1;
        if (field == &memory.free) present |= 2;
        if (field == &memory.available) present |= 4;
    }
    return present == 7 && memory.total && memory.free <= memory.total && memory.available <= memory.total;
}

inline int sample(Memory &memory)
{
    const int fd = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return errno;
    char data[4096];
    ssize_t n;
    do {
        n = read(fd, data, sizeof data - 1);
    } while (n < 0 && errno == EINTR);
    const int error = n < 0 ? errno : 0;
    close(fd);
    if (error) return error;
    data[n] = 0;
    return parse(data, memory) ? 0 : EIO;
}

} // namespace honguo::pressure
