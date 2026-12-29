// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <unistd.h>

namespace honguo {

struct DebugTrace {
    DebugTrace() = default;
    DebugTrace(const DebugTrace &) = delete;
    DebugTrace &operator=(const DebugTrace &) = delete;
    ~DebugTrace() { if (trace >= 0) close(trace); }

    // Keep the last boot diagnostics only in the app's private debug area.
    // Guest processes receive a pipe, never the file or its directory.
    int trace = -1;
    std::string path;
    size_t used = 0;
    void beginTrace(const std::string &file)
    {
        path = file;
        unlink((path + ".previous").c_str());
        unlink(path.c_str());
        trace = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    }
    void record(const char *data, size_t size)
    {
        if (trace < 0) return;
        if (used + size > 4 * 1024 * 1024) {
            close(trace);
            trace = -1;
            if (rename(path.c_str(), (path + ".previous").c_str())) return;
            trace = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (trace < 0) return;
            used = 0;
        }
        while (size) {
            const ssize_t written = write(trace, data, size);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) {
                close(trace);
                trace = -1;
                return;
            }
            used += written;
            data += written;
            size -= written;
        }
    }
};

} // namespace honguo
