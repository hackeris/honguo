// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace honguo {

struct DebugTrace {
    DebugTrace() = default;
    DebugTrace(const DebugTrace &) = delete;
    DebugTrace &operator=(const DebugTrace &) = delete;
    ~DebugTrace() { if (trace >= 0) close(trace); }

    // Keep the current tail and the preceding session's last segment in the
    // private debug area. A recovery must leave the failed boot's tail available.
    // Guest processes receive a pipe; the supervisor owns the files.
    int trace = -1;
    std::string path;
    size_t used = 0;
    void beginTrace(const std::string &file)
    {
        path = file;
        reopen(true);
    }
    void record(const char *data, size_t size)
    {
        if (trace < 0) return;
        if (used + size > 4 * 1024 * 1024) {
            reopen(false);
            if (trace < 0) return;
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

private:
    bool isCurrent() const
    {
        struct stat openFile{}, namedFile{};
        return trace >= 0 && !fstat(trace, &openFile) && !lstat(path.c_str(), &namedFile) &&
            openFile.st_dev == namedFile.st_dev && openFile.st_ino == namedFile.st_ino;
    }

    void reopen(bool sessionStart)
    {
        // A retiring GPU can still be logging while its replacement starts.
        // Serialize renames and let only the owner of the named file rotate it.
        const int lock = open((path + ".lock").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        const bool locked = lock >= 0 && !flock(lock, LOCK_EX);
        const bool ownsPath = locked && (sessionStart || isCurrent());
        if (trace >= 0) close(trace);
        trace = -1;
        if (ownsPath) {
            const auto backup = path + (sessionStart ? ".last-session" : ".previous");
            if (!rename(path.c_str(), backup.c_str()) || errno == ENOENT) {
                if (sessionStart) unlink((path + ".previous").c_str());
                trace = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
                used = 0;
            }
        }
        if (lock >= 0) close(lock);
    }
};

} // namespace honguo
