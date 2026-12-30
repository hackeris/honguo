// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_profile.h"
#include <cassert>
#include <cstdio>
#include <thread>

int main()
{
    using namespace honguo::cache_profile;
    Sample off;
    off.finish(launch.cold);
    assert(!off.start && !launch.cold.calls.load());
    constexpr Time start = 5000;
    launch.reset(start);
    assert(!launch.claim(start + Profile::interval - 1));
    assert(launch.claim(start + Profile::interval));
    assert(!launch.claim(start + Profile::interval));
    // A delayed IPC entry skips earlier intervals. Concurrent calls
    // can claim this time only once.
    std::atomic<unsigned> winners{};
    auto run = [&] {
        if (launch.claim(start + 3 * Profile::interval)) ++winners;
        for (int i = 0; i < 1000; ++i) launch.packed.add(12);
    };
    std::thread worker(run);
    run();
    worker.join();
    assert(winners == 1 && launch.packed.calls == 2000 && launch.packed.us == 24000);
    assert(launch.claim(start + Profile::window));
    assert(!launch.claim(start + 2 * Profile::window));
    launch.reset(honguo::monotonicUs() - Profile::interval);
    Sample on;
    on.finish(launch.protect);
    launch.data.add(43);
    unsigned reports = 0;
    errno = E2BIG;
    launch.report([&](const char *, int pid, Time age, unsigned cold, Time,
                      unsigned packed, Time packedUs, unsigned data, Time dataUs,
                      unsigned protect, Time) {
        assert(pid == getpid() && age >= Profile::interval);
        assert(!cold && !packed && !packedUs && data == 1 && dataUs == 43 && protect == 1);
        ++reports;
        errno = ERANGE;
    });
    assert(reports == 1 && errno == E2BIG);
    launch.reset();
    launch.report([&](auto...) { ++reports; });
    assert(!launch.next.load() && reports == 1);
    puts("Cache timings: disabled, sampling, concurrency, reset and expiry OK");
}
