// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/gpu_control.h"

#include <cassert>
#include <cstdio>
#include <unistd.h>

using namespace honguo::gpu;

int main()
{
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) == 0);
    pollfd monitor{pair[1], 0, 0};
    pollfd host{pair[1], POLLIN, 0};
    auto pending = [&] {
        // A diagnostic packet must never be interpreted as owner death.
        assert(poll(&monitor, 1, 0) == 0);
        assert(poll(&host, 1, 0) == 1);
    };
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
    puts("GPU diagnostic control channel passed");
}
