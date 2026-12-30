// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/gpu_control.h"

#include <cassert>
#include <cstdio>
#include <unistd.h>

using namespace honguo::gpu;

int main()
{
    using namespace std::chrono;
    const steady_clock::time_point now{seconds(10)};
    DisplayRecovery recovery;
    assert(recovery.restart(now));
    assert(!recovery.restart(now + milliseconds(179999)));
    assert(recovery.restart(now + minutes(3)));
    assert(!recovery.restart(now + minutes(4)));

    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) == 0);
    pollfd monitor{pair[1], 0, 0};
    pollfd host{pair[1], POLLIN, 0};
    auto pending = [&] {
        // A diagnostic packet must never be interpreted as owner death.
        assert(poll(&monitor, 1, 0) == 0);
        assert(poll(&host, 1, 0) == 1);
    };
    uint32_t report = 0;
    assert(readCompletion(pair[0], report) == Completion::Pending);
    const uint32_t results[] = {63, 84};
    assert(write(pair[1], results, 1) == 1);
    assert(write(pair[1], results, sizeof results) == sizeof results);
    assert(write(pair[1], results, sizeof report) == sizeof report);
    assert(readCompletion(pair[0], report) == Completion::Invalid);
    assert(readCompletion(pair[0], report) == Completion::Invalid);
    assert(readCompletion(pair[0], report) == Completion::Reported && report == results[0]);
    assert(readCompletion(pair[0], report) == Completion::Pending);
    assert(requestCounters(pair[0]));
    pending();
    assert(takeRequest(host) && !takeRequest(host));
    uint32_t invalid[] = {kCounters, 0};
    assert(write(pair[0], invalid, sizeof invalid) == sizeof invalid);
    assert(write(pair[0], invalid, 1) == 1);
    assert(write(pair[0], invalid + 1, 4) == 4);
    for (int index = 0; index < 3; ++index) {
        pending();
        assert(!takeRequest(host));
    }
    // A stalled host cannot stall a stack request. Owner exit wins even
    // when queued requests have not been read.
    int n = 0;
    while (requestCounters(pair[0])) ++n;
    assert(n && (errno == EAGAIN || errno == EWOULDBLOCK));
    pending();
    close(pair[0]);
    assert(poll(&monitor, 1, 1000) == 1 && (monitor.revents & POLLHUP));
    assert(poll(&host, 1, 0) == 1 && !takeRequest(host) && host.fd == -1);
    assert(!requestCounters(pair[1]));
    close(pair[1]);

    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair));
    assert(write(pair[1], results, sizeof report) == sizeof report);
    close(pair[1]);
    assert(readCompletion(pair[0], report) == Completion::Reported && report == results[0]);
    assert(readCompletion(pair[0], report) == Completion::Closed);
    close(pair[0]);
    puts("GPU diagnostic control channel passed");
}
