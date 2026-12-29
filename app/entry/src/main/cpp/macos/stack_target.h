// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <sys/types.h>
#include <unordered_set>

namespace honguo::stack_target {

struct Status {
    uid_t owner = static_cast<uid_t>(-1);
    pid_t leader = -1;
    pid_t parent = -1;
    unsigned long long caught = 0;
};

inline int readStatus(pid_t pid, Status& status)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/status", pid);
    FILE *input = fopen(path, "re");
    if (!input) return errno;
    char line[256];
    while (fgets(line, sizeof line, input)) {
        if (sscanf(line, "Tgid: %d", &status.leader) == 1) continue;
        if (sscanf(line, "PPid: %d", &status.parent) == 1) continue;
        if (sscanf(line, "Uid: %u", &status.owner) == 1) continue;
        (void)sscanf(line, "SigCgt: %llx", &status.caught);
    }
    fclose(input);
    return 0;
}

// Terminal -> login -> shell is a common case. Require a live chain of
// same-UID process leaders rooted at *this* desktop's launchd. Recheck
// the target before the caller sends iDroid's fixed diagnostic signal.
template<class Read>
int check(pid_t target, pid_t root, uid_t uid, Read read)
{
    if (target <= 1 || root <= 1) return EPERM;
    constexpr auto dump = 1ull << (SIGPWR - 1);
    pid_t firstParent = -1;
    std::unordered_set<pid_t> seen;
    for (pid_t pid = target; ; ) {
        if (pid <= 1 || !seen.insert(pid).second) return EPERM;
        Status status;
        if (int e = read(pid, status)) return e;
        if (status.owner != uid || status.leader != pid) return EPERM;
        if (pid == target) {
            if (!(status.caught & dump)) return EPERM;
            firstParent = status.parent;
        }
        if (pid == root) break;
        pid = status.parent;
    }
    Status again;
    if (int e = read(target, again)) return e;
    return again.owner == uid && again.leader == target && again.parent == firstParent &&
        (again.caught & dump) ? 0 : EPERM;
}

} // namespace honguo::stack_target
