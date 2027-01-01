// SPDX-License-Identifier: GPL-3.0-or-later
#include "darwin.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/resource.h>

int main()
{
    rusage in{};
    in.ru_utime = {111, 222};
    in.ru_stime = {333, 444};
    in.ru_maxrss = 1;
    in.ru_ixrss = 2;
    in.ru_idrss = 3;
    in.ru_isrss = 4;
    in.ru_minflt = 5;
    in.ru_majflt = 6;
    in.ru_nswap = 7;
    in.ru_inblock = 8;
    in.ru_oublock = 9;
    in.ru_msgsnd = 10;
    in.ru_msgrcv = 11;
    in.ru_nsignals = 12;
    in.ru_nvcsw = 13;
    in.ru_nivcsw = 14;
    uint64_t out[20];
    memset(out, 0xaa, sizeof out);
    idroid::darwin::rusage_from_linux(in, out + 1);
    const uint64_t expected[] = {111, 222, 333, 444, 1024, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    static_assert(sizeof expected == 144);
    assert(out[0] == 0xaaaaaaaaaaaaaaaaULL && out[19] == out[0]);
    assert(!memcmp(out + 1, expected, sizeof expected));
    puts("Darwin rusage: 144 bytes, counters and guard words OK");
    namespace d = idroid::darwin;
    const int watch = d::open_flags_to_linux(d::O_EVTONLY_ | d::O_CLOEXEC_);
    // Darwin permits reads and flock on O_EVTONLY descriptors.
    assert(!(watch & O_PATH) && (watch & O_ACCMODE) == O_RDONLY &&
           (watch & O_CLOEXEC) && !d::open_modifies(watch));
    assert(!d::open_modifies(d::open_flags_to_linux(d::O_DIRECTORY_)));
    const int writes[] = {d::O_WRONLY_, d::O_RDWR_, d::O_TRUNC_, d::O_APPEND_, d::O_CREAT_};
    for (int flags : writes) assert(d::open_modifies(d::open_flags_to_linux(flags)));
    puts("Darwin O_EVTONLY: ordinary read descriptors, with modification detection intact");
}
