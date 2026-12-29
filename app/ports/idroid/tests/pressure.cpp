// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/pressure.h"
#include <cassert>
#include <cstdio>

using namespace honguo::pressure;

int main()
{
    Memory m;
    assert(!parse("", m));
    assert(!parse("MemTotal: 1000000 kB\nMemFree: 340000 kB\n", m));
    assert(!parse("MemTotal: 12087224 kB\nMemFree: -1 kB\nMemAvailable: 4096000 kB\n", m));
    assert(!parse("MemTotal: 12087224 kB\nMemFree: 18446744073709551616 kB\nMemAvailable: 4096000 kB\n", m));
    assert(!parse("MemTotal: 12087224 kB\nMemFree: 520000 MB\nMemAvailable: 4096000 kB\n", m));
    assert(parse("MemTotal: 12087224 kB\nMemFree: 520000 kB\nMemAvailable: 4096000 kB\n", m));
    assert(m.low());
    assert(parse("MemTotal: 12087224 kB\nMemFree: 1106540 kB\nMemAvailable: 5518336 kB\n"
        "SwapFree: 11274432 kB\nShmem: 76680 kB\nPageTables: 137768 kB\nCmaFree: 948200 kB\n"
        "GpuTotalUsed: 56252 kB\n", m));
    assert(!m.low() && m.shmem == 76680 && m.tables == 137768 && m.gpu == 56252 && m.cma == 948200);
    Monitor monitor;
    for (int i = 0; i < 90; ++i) assert(!monitor.exhausted(0));
    monitor.holding = true;
    for (int i = 0; i < 90; ++i) assert(!monitor.exhausted(1));
    for (unsigned i = 2; i < 321; ++i) assert(!monitor.exhausted(i));
    assert(monitor.exhausted(321));
    monitor.holding = false;
    assert(!monitor.exhausted(500));
    monitor.holding = true;
    assert(monitor.exhausted(800));
    monitor.holding = false;
    m.free = 748600;
    for (int i = 0; i < 10; ++i) assert(!monitor.stop(m));
    m.available = 4320000;
    assert(!monitor.stop(m) && !monitor.stop(m));
    m.free = 900000;
    assert(!monitor.stop(m));
    Monitor services;
    assert(!services.stop(m, true) && services.holding);
    m.free = 1030000;
    assert(!services.stop(m, true) && services.holding);
    m.free = 1240000;
    assert(!services.stop(m, true) && !services.holding);
    m.free = 825000;
    assert(services.stop(m, true));
    m.free = 730000;
    assert(!monitor.stop(m) && !monitor.stop(m) && monitor.stop(m));
    m.free = 520000;
    assert(Monitor{}.stop(m));
    m.free = 1106540;
    m.tables = 238000;
    assert(!monitor.stop(m) && monitor.holding);
    m.tables = 231000;
    assert(!monitor.stop(m) && monitor.holding);
    m.tables = 199000;
    assert(!monitor.stop(m) && !monitor.holding);
    m.tables = 260000;
    assert(monitor.stop(m));
    m.tables = 360000;
    assert(Monitor{}.stop(m));
    {
        Monitor headroom;
        auto fresh = m;
        fresh.free = 1480000;
        fresh.tables = 138 * 1024;
        fresh.kernel = 173 * 1024;
        assert(!headroom.stop(fresh, true));
        fresh.tables = 248 * 1024;
        fresh.kernel = 235 * 1024;
        assert(!headroom.stop(fresh, true) && !headroom.holding);
        fresh.kernel = 271 * 1024;
        assert(!headroom.stop(fresh, true) && headroom.cautious && !headroom.holding);
        fresh.kernel = 290 * 1024;
        assert(!headroom.stop(fresh, true) && headroom.holding);
        fresh.kernel = 240 * 1024;
        assert(!headroom.stop(fresh, true) && !headroom.holding);
        fresh.tables = 259 * 1024;
        assert(!headroom.stop(fresh, true) && headroom.cautious && !headroom.holding);
        fresh.kernel = 294 * 1024;
        assert(headroom.stop(fresh, true));
        fresh.kernel = UINT64_MAX;
        assert(headroom.stop(fresh, true));
    }
    {
        // Reproduce the Pad baseline and the first demand-paged boot. The
        // service can proceed at a reduced rate at 258 MiB of page tables.
        Monitor pad;
        auto sample = m;
        sample.free = 1624328;
        sample.available = 4730880;
        sample.tables = 202652;
        sample.kernel = 221558;
        assert(!pad.stop(sample));
        sample.free = 1269856;
        sample.available = 4409344;
        sample.tables = 264312;
        sample.kernel = 261535;
        assert(!pad.stop(sample, true) && !pad.holding && pad.cautious);
        sample.free = 961928;
        assert(!pad.stop(sample, true) && pad.holding);
        for (unsigned i = 1; i <= 319; ++i) assert(!pad.exhausted(i));
        sample.free = 1080000;
        assert(!pad.stop(sample, true) && !pad.holding && !pad.exhausted(320));
        sample.free = 778 * 1024;
        assert(pad.stop(sample, true));
        sample.free = 1300000;
        sample.tables = 364 * 1024;
        assert(pad.stop(sample, true));
    }
    struct Task { bool used, exited; };
    Task tasks[] = {{true, false}, {false, false}, {true, true}};
    {
        SessionBudget session(true);
        assert(!canSpawn(tasks, "org.cups.cupsd"));
        assert(budget->denied == 0 && budget->postponed == 1);
        assert(canSpawn(tasks, "com.apple.authd"));
        assert(canSpawn(tasks, "com.apple.WindowServer"));
        assert(canSpawn(tasks, "org.cups.cupsd.other"));
        budget->starting = false;
        assert(canSpawn(tasks, "org.cups.cupsd"));
        assert(budget && canSpawn(tasks) && budget->peak == 2);
        tasks[1].used = true;
        assert(canSpawn(tasks) && budget->peak == 3);
        Task many[200]{};
        for (auto &task : many) task.used = true;
        assert(canSpawn(many) && budget->peak == 201 && budget->denied == 0);
        tasks[0].exited = true;
        assert(canSpawn(tasks));
        budget->hold = true;
        assert(!canSpawn(tasks) && !canSpawn(many) && budget->denied == 2);
        budget->hold = false;
        assert(canSpawn(tasks));
    }
    assert(!budget && canSpawn(tasks));
    Budget burst{};
    assert(delayMicros(burst, 0) == 0);
    burst.peak = 12;
    assert(delayMicros(burst, 100) == 0);
    assert(delayMicros(burst, 100) == 95000);
    for (int i = 0; i < 15; ++i) assert(delayMicros(burst, 100) == 95000);
    assert(delayMicros(burst, 95100) == 0);
    for (int i = 0; i < 14; ++i) assert(delayMicros(burst, 95100) == 95000);
    assert(delayMicros(burst, 95101) == 94999);
    burst.peak = 31;
    assert(delayMicros(burst, 1000000) == 0);
    assert(delayMicros(burst, 1020000) == 160000);
    burst.cautious = true;
    assert(delayMicros(burst, 2000000) == 0);
    assert(delayMicros(burst, 2020000) == 340000);
    burst.hold = true;
    assert(delayMicros(burst, 1020000) == 0);
    char proxy[] = "/usr/libexec/xpcproxy", service[] = "com.apple.WindowServer", privateArg[] = "file name";
    char *args[] = {proxy, service, nullptr};
    assert(!strcmp(systemLabel(proxy, args), service));
    args[1] = privateArg;
    assert(!strcmp(systemLabel(proxy, args), "(other)"));
    assert(!strcmp(systemLabel("/bin/sh", args), "(other)"));
    m.available = 1400000;
    assert(m.low());
    m.total = 32 * 1024 * 1024;
    m.available = 4096000;
    assert(!m.low());
    assert(!sample(m) && m.total);
    puts("desktop pressure: sampling, malformed inputs and low-free reserve OK");
}
