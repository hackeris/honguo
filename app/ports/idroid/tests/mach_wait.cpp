// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/mach_wait.h"
#include "ohos/mach_pending.h"
#include <type_traits>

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
    static_assert(std::is_trivial_v<honguo::MachPending>);
    honguo::MachPending pending;
    pending.clear();
    pending.report(17, never);
    assert(calls == 2);
    pending.begin(honguo::monotonicUs() - 30000, 321, 778, 49);
    pending.report(17, [&](const char *, int tid, auto elapsed, unsigned port, unsigned msg, int peer) {
        assert(tid == 17 && elapsed >= 30000 && port == 321 && msg == 778 && peer == 49);
        ++calls;
    });
    pending.clear();
    pending.report(17, never);
    assert(calls == 3);
    pending.begin(honguo::monotonicUs(), 322, 0, -1);
    pending.report(18, [&](const char *, int tid, auto, unsigned port, unsigned msg, int peer) {
        assert(tid == 18 && port == 322 && !msg && peer == -1);
        ++calls;
    });
    assert(calls == 4);
    puts("Mach timing: opt-in, send, receive-only, in-progress dump and reset OK");
}
