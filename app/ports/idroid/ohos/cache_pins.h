// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <bitset>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace honguo::cache_pins {

// Opened by the loader before the guest starts. Every descendant retains
// its own read-only descriptors across guest exec, just like the template
// for __DATA. No allocations or new descriptors in a running guest.
// Rebuilding the image is single threaded. Otherwise this set is immutable.
class Sources {
    std::bitset<32768> files;

public:
    int keep(int source, int floor)
    {
        if (floor < 0 || static_cast<size_t>(floor) >= files.size() ||
            (fcntl(source, F_GETFL) & O_ACCMODE) != O_RDONLY) return -1;
        const int fd = fcntl(source, F_DUPFD_CLOEXEC, floor);
        if (fd < 0) return -1;
        if (static_cast<size_t>(fd) >= files.size()) {
            close(fd);
            return -1;
        }
        files[fd] = true;
        return fd;
    }

    bool any() const { return files.any(); }

    bool owns(int fd) const
    {
        return static_cast<unsigned>(fd) < files.size() && files[fd];
    }

    void reset()
    {
        for (size_t i = 0; i < files.size(); ++i)
            if (files[i]) close(static_cast<int>(i));
        files.reset();
    }
};

inline Sources files;

} // namespace honguo::cache_pins
