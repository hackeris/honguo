// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "runtime_fd.h"
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>

namespace honguo::runtime_fd {

// Run once in the isolated, single-threaded supervisor child, after
// inherited descriptors have been detached and before any guest code.
// A disconnected native logger has no endpoint to discover. Test the
// low slots that an application runtime normally obtains at startup.
// Only our private socketpairs are inspected. No log bytes are retained.
inline int probeCallbacks()
{
    struct Probe { int slot, receiver; ino_t inode; } probes[probeLimit]{};
    // Keep the receiving ends outside the probed range. A small soft
    // limit shortens this range instead of failing an unrelated startup.
    rlimit files{};
    int limit = probeLimit;
    if (!getrlimit(RLIMIT_NOFILE, &files) && files.rlim_cur < 2 * probeLimit)
        limit = static_cast<int>(files.rlim_cur / 2);
    unsigned count = 0;
    int error = 0;
    while (limit > 3 && count < static_cast<unsigned>(limit - 3)) {
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair)) {
            error = errno;
            break;
        }
        if (pair[0] < 3 || pair[0] >= limit) {
            close(pair[0]);
            close(pair[1]);
            break;
        }
        struct stat st{};
        int rx = fstat(pair[0], &st) ? -1 : fcntl(pair[1], F_DUPFD_CLOEXEC, limit);
        if (rx < 0) error = errno;
        close(pair[1]);
        if (error) { close(pair[0]); break; }
        probes[count++] = {pair[0], rx, st.st_ino};
    }
    if (!error && count) {
        auto *observed = static_cast<uint64_t *>(mmap(nullptr, sizeof(uint64_t), PROT_READ | PROT_WRITE,
                                                      MAP_SHARED | MAP_ANONYMOUS, -1, 0));
        if (observed == MAP_FAILED) error = errno;
        else {
            pid_t child = fork();
            if (!child) {
                uint64_t slots = 0;
                for (unsigned i = 0; i < count; ++i) {
                    const auto &p = probes[i];
                    struct stat st{};
                    char byte;
                    if (fstat(p.slot, &st) || st.st_ino != p.inode || !S_ISSOCK(st.st_mode) ||
                        recv(p.receiver, &byte, 1, MSG_DONTWAIT) >= 0)
                        slots |= hint(p.slot);
                }
                *observed = slots;
                _exit(0);
            }
            if (child < 0) error = errno;
            else {
                int status;
                pid_t done;
                do { done = waitpid(child, &status, 0); } while (done < 0 && errno == EINTR);
                if (done < 0) error = errno;
                else if (!WIFEXITED(status) || WEXITSTATUS(status)) error = EIO;
                else callbackSlots = *observed;
            }
            munmap(observed, sizeof(uint64_t));
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        close(probes[i].slot);
        close(probes[i].receiver);
    }
    return error ? error : protectCallbacks();
}

} // namespace honguo::runtime_fd
