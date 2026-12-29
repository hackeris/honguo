// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <new>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

namespace honguo::pressure {

// Account for reservations as well as live tasks. The caller holds the
// shared process table lock from admission until the slot is marked used.
struct Budget {
    unsigned capacity;
    std::atomic<unsigned> peak{}, denied{};
    std::atomic<bool> hold{};
    std::atomic<bool> starting{true};
    std::atomic<unsigned> postponed{};
    std::atomic<uint64_t> nextMicros{};
};
inline Budget *budget = nullptr;

// Bound the concurrency of launchd's initial burst. A single service
// after an idle period incurs no delay. This is only a pacing hint,
// independent of admission and the supervisor's memory limits.
inline unsigned delayMicros(Budget &tasks, uint64_t now)
{
    if (tasks.hold.load()) return 0;
    const unsigned peak = tasks.peak.load();
    if (peak < 10) return 0;
    const unsigned interval = peak < 28 ? 95000 : 180000;
    uint64_t next = tasks.nextMicros.load();
    for (;;) {
        const auto delay = next > now ? next - now : 0;
        if (delay >= 2 * interval) return 2 * interval;
        if (tasks.nextMicros.compare_exchange_weak(next, now + delay + interval)) return delay;
    }
}

inline void pace()
{
    if (!budget) return;
    timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return;
    const unsigned us = delayMicros(*budget, uint64_t(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000);
    if (us) usleep(us);
}

// Log a fixed system service identifier only, never arbitrary arguments,
// document names, or user application identifiers.
inline const char *systemLabel(const char *path, char *const *args)
{
    if (strcmp(path, "/usr/libexec/xpcproxy") || !args || !args[0] || !args[1]) return "(other)";
    const char *job = args[1];
    if (strncmp(job, "com.apple.", 10) && strncmp(job, "org.cups.", 9) && strncmp(job, "dev.idroid.", 11))
        return "(other)";
    const size_t n = strnlen(job, 96);
    if (n >= 96 || strspn(job, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != n)
        return "(other)";
    return job;
}

// Leave space for the login session during the initial launchd burst.
// These jobs can be retried later without editing the system job cache.
inline bool background(const char *label)
{
    constexpr const char *jobs[] = {
        "org.cups.cupsd", "com.apple.airportd", "dev.idroid.location",
        "com.apple.locationd", "com.apple.geod",
        "com.apple.PerfPowerTelemetryClientRegistrationService",
        "com.apple.mediaremoted", "com.apple.contextstored"
    };
    if (!label) return false;
    for (const auto *name : jobs)
        if (!strcmp(label, name)) return true;
    return false;
}

struct SessionBudget {
    explicit SessionBudget(unsigned capacity)
    {
        if (!capacity) return;
        void *p = mmap(nullptr, sizeof(Budget), PROT_READ | PROT_WRITE,
                       MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (p != MAP_FAILED) budget = new (p) Budget{capacity};
    }
    SessionBudget(const SessionBudget &) = delete;
    SessionBudget &operator=(const SessionBudget &) = delete;
    ~SessionBudget()
    {
        if (budget) munmap(budget, sizeof(Budget));
        budget = nullptr;
    }
};

template<class Tasks> bool canSpawn(const Tasks &tasks, const char *label = nullptr)
{
    if (!budget) return true;
    unsigned live = 0;
    for (const auto &task : tasks)
        if (task.used && !task.exited) ++live;
    if (live >= budget->capacity || budget->hold.load()) {
        budget->denied.fetch_add(1);
        return false;
    }
    if (budget->starting.load() && background(label) && budget->postponed.load() < 64) {
        budget->postponed.fetch_add(1);
        return false;
    }
    if (budget->peak.load() <= live) budget->peak.store(live + 1);
    return true;
}

// The tablet can fail order-zero allocations during fork while reporting
// several GiB of MemAvailable. Track the immediately free pool separately.
// All counters are system-wide KiB; summing child RSS would count shared
// caches once for every service.
struct Memory {
    uint64_t total{}, free{}, available{}, tables{}, kernel{}, shmem{}, gpu{}, cma{}, anon{};

    uint64_t reserve() const
    {
        constexpr uint64_t cap = 768 * 1024;
        return total / 16 < cap ? total / 16 : cap;
    }

    bool low() const
    {
        // Temporary dips during package installation and file reads are
        // common. Keep a hard margin before the observed fork failures.
        return free < reserve() * 5 / 6 || available < reserve() * 2;
    }
};

struct Monitor {
    unsigned consecutive{};
    uint64_t initialTables{};
    unsigned limitedSamples{};
    unsigned previousDenials{};
    unsigned quiet{};
    bool holding{};

    // Leave running services intact during short bursts. After two
    // seconds without a rejected reservation, start a fresh interval.
    bool exhausted(unsigned denied)
    {
        if (previousDenials != denied) {
            if (denied - previousDenials > 256) return true;
            previousDenials = denied;
            quiet = 0;
        } else if (!limitedSamples || ++quiet >= 40) {
            limitedSamples = 0;
            return false;
        }
        return ++limitedSamples >= 320;
    }

    bool stop(const Memory &mem, bool services = false)
    {
        if (mem.low()) return true;
        if (!initialTables) initialTables = mem.tables;
        const auto growth = mem.tables > initialTables ? mem.tables - initialTables : 0;
        // A lower initial page-table footprint leaves room for additional
        // guest services. Borrow only that headroom, with a separate cap
        // covering slab growth (fork allocates mapping metadata as well).
        constexpr uint64_t mib = 1024;
        const bool accounted = mem.tables && mem.kernel;
        const uint64_t extra = accounted && initialTables < 166 * mib
            ? 166 * mib - (initialTables > 134 * mib ? initialTables : 134 * mib) : 0;
        if (growth >= 112 * mib + extra || mem.tables >= 272 * mib) return true;
        if (accounted && mem.kernel >= 536 * mib - mem.tables) return true;
        // While services start, several outstanding execs can allocate at
        // once. Leave more room than during the single-process cache build.
        if (services && mem.free < mem.reserve() * 7 / 6) return true;
        if (growth >= 96 * mib + extra || mem.tables >= 256 * mib ||
            (accounted && mem.kernel >= 518 * mib - mem.tables) ||
            (services && mem.free < mem.reserve() * 4 / 3)) holding = true;
        if (growth < 90 * mib + extra && mem.tables < 250 * mib &&
            (!accounted || mem.kernel < 510 * mib - mem.tables) &&
            (!services || mem.free >= mem.reserve() * 3 / 2)) holding = false;
        // Only treat the upper band as pressure when available memory
        // is also falling short, or page tables take a large fraction.
        if (mem.free < mem.reserve() &&
            (mem.available < mem.reserve() * 6 || holding)) {
            if (++consecutive >= 3) return true;
        } else {
            consecutive = 0;
        }
        return false;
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
