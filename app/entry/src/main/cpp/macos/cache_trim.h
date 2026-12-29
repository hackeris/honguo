// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace honguo {

// The relocated data and executable pages have separate backing. Release
// clean source pages after bursts of demand reads, without delaying a fork.
// Visit a small batch per supervisor tick so stop and limit messages run too.
class CacheTrim {
    using Clock = std::chrono::steady_clock;
    Clock::time_point next{};
    unsigned lastCopies = 0;
    DIR *cache = nullptr;
public:
    CacheTrim() = default;
    CacheTrim(const CacheTrim &) = delete;
    CacheTrim &operator=(const CacheTrim &) = delete;
    ~CacheTrim() { if (cache) closedir(cache); }

    void tick(const char *dir, unsigned copies, Clock::time_point now)
    {
        if (!cache) {
            if (now < next || copies - lastCopies < 128) return;
            next = now + std::chrono::seconds(1);
            lastCopies = copies;
            const std::string path = std::string(dir) +
                "/macos/root/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld";
            cache = opendir(path.c_str());
            if (!cache) return;
        }
        for (unsigned batch = 0; batch < 8; ++batch) {
            const auto *entry = readdir(cache);
            if (!entry) {
                closedir(cache);
                cache = nullptr;
                return;
            }
            constexpr char prefix[] = "dyld_shared_cache_arm64e";
            const char *name = entry->d_name;
            if (strncmp(name, prefix, sizeof prefix - 1)) continue;
            const char *tail = name + sizeof prefix - 1;
            if (*tail == '.' && tail[1] >= '0' && tail[1] <= '9') {
                ++tail;
                tail += strspn(tail, "0123456789");
            }
            if (*tail && strcmp(tail, ".dylddata")) continue;
            int fd = openat(dirfd(cache), name, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
            if (fd < 0) continue;
            struct stat st{};
            if (!fstat(fd, &st) && S_ISREG(st.st_mode))
                posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
            close(fd);
        }
    }
};

} // namespace honguo
