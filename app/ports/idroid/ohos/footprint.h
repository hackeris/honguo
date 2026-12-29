// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef HONGUO_DEBUG_FAULTS
#include "cache_history.h"
#include "log.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace honguo {

#ifdef HONGUO_DEBUG_FAULTS
// Read only our own kernel counter. No VMA enumeration on the exec path.
inline int pageTablesKiB()
{
    const int saved = errno;
    int value = -1;
    const int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        char data[2048];
        const ssize_t n = read(fd, data, sizeof data - 1);
        close(fd);
        if (n > 0) {
            data[n] = 0;
            if (auto line = strstr(data, "\nVmPTE:")) sscanf(line, " VmPTE: %d", &value);
        }
    }
    errno = saved;
    return value;
}
#endif

inline void traceFootprint(const char *stage)
{
#ifdef HONGUO_DEBUG_FAULTS
    if (!::idroid::log_on(::idroid::Log::kLoad) || !cache_text::history || cache_text::leader != getpid()) return;
    const int saved = errno;
    unsigned tables = 0, shared = 0, anon = 0, files = 0, rss = 0, maps = 0;
    if (FILE *status = fopen("/proc/self/status", "re")) {
        char line[256];
        while (fgets(line, sizeof line, status)) {
            if (sscanf(line, "VmPTE: %u", &tables) == 1) continue;
            if (sscanf(line, "VmRSS: %u", &rss) == 1) continue;
            if (sscanf(line, "RssAnon: %u", &anon) == 1) continue;
            if (sscanf(line, "RssFile: %u", &files) == 1) continue;
            sscanf(line, "RssShmem: %u", &shared);
        }
        fclose(status);
    }
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        char block[4096];
        ssize_t n;
        while ((n = read(fd, block, sizeof block)) > 0)
            for (ssize_t i = 0; i < n; ++i)
                if (block[i] == '\n') ++maps;
        close(fd);
    }
    fprintf(stderr, "host-loader %s KiB tables=%u rss=%u anon=%u files=%u shared=%u maps=%u\n",
            stage, tables, rss, anon, files, shared, maps);
    errno = saved;
#else
    (void)stage;
#endif
}

} // namespace honguo
