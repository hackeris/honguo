// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <time.h>

namespace honguo {

// Same epoch as the GPU queue samples. Do not mix guest or wall clocks
// with the host measurements during login or a time zone change.
inline unsigned long long monotonicUs()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000000ull + now.tv_nsec / 1000;
}

} // namespace honguo
