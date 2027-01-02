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
        // A control packet must never be interpreted as owner death.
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
    assert(request(pair[0], Control::Counters));
    pending();
    assert(takeRequest(host) == Control::Counters && takeRequest(host) == Control::None);
    assert(request(pair[0], Control::PanelHidden));
    assert(request(pair[0], Control::PanelVisible));
    pending();
    assert(takeRequest(host) == Control::PanelHidden);
    assert(takeRequest(host) == Control::PanelVisible);
    assert(takeRequest(host) == Control::None);
    uint32_t invalid[] = {static_cast<uint32_t>(Control::PanelHidden), 0};
    assert(write(pair[0], invalid, sizeof invalid) == sizeof invalid);
    assert(write(pair[0], invalid, 1) == 1);
    assert(write(pair[0], invalid + 1, 4) == 4);
    for (int index = 0; index < 3; ++index) {
        pending();
        assert(takeRequest(host) == Control::None);
    }
    // A stalled host cannot stall a stack request. Owner exit wins even
    // when queued requests have not been read.
    int n = 0;
    while (request(pair[0], Control::Counters)) ++n;
    assert(n && (errno == EAGAIN || errno == EWOULDBLOCK));
    pending();
    close(pair[0]);
    assert(poll(&monitor, 1, 1000) == 1 && (monitor.revents & POLLHUP));
    assert(poll(&host, 1, 0) == 1 && takeRequest(host) == Control::None && host.fd == -1);
    assert(!request(pair[1], Control::Counters));
    close(pair[1]);

    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair));
    assert(write(pair[1], results, sizeof report) == sizeof report);
    close(pair[1]);
    assert(readCompletion(pair[0], report) == Completion::Reported && report == results[0]);
    assert(readCompletion(pair[0], report) == Completion::Closed);
    close(pair[0]);
    puts("GPU diagnostic and panel visibility control channel passed");
}
