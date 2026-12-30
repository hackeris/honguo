// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/mach_wait.h"

#include <cassert>
#include <cstdio>

struct Args {
    uint64_t options;
    uint32_t id;
};

int main()
{
    using honguo::MachWait;
    Args both{0x100000003ull, 91};
    int calls = 0;
    auto never = [&](auto...) { ++calls; };
    MachWait off(false);
    off.receiving();
    off.finish(both, 0, never);
    assert(!off.start && !off.receiveStart && calls == 0);

    MachWait wait(true);
    wait.destination = 44;
    wait.source = 78; // receive right transferred after the send
    wait.message = 100;
    wait.receiving();
    assert(wait.receiveStart >= wait.start && wait.receiveStart > 25000);
    wait.start = wait.receiveStart - 25000;
    auto capture = [&](const char *, auto time, int pid, int tid, unsigned op, unsigned sent,
                       int to, auto sendTime, int from, unsigned received, auto recvTime, auto status) {
        assert(time == wait.start && pid == getpid() && tid == gettid());
        assert(from == 78 && received == 100 && recvTime <= honguo::monotonicUs() - time);
        if (op == 3) {
            assert(sent == 91 && to == 44 && sendTime == 25000 && !status);
        } else {
            assert(op == 2 && !sent && to == -1 && !sendTime && status == 42);
        }
        ++calls;
    };
    wait.finish(both, 0, capture);
    wait.destination = -1;
    wait.receiveStart = wait.start;
    wait.finish(Args{2, 311}, 42, capture);
    assert(calls == 2);
    puts("Mach timing: opt-in, send, separate source and receive-only call OK");
}
