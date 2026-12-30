// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace honguo {

// Request and acknowledgement use the same units. Zero disables one
// indicator for a debug session. Limits never affect guest job selection.
struct MemoryLimits {
    // A warm Pad may transiently have under 420 MiB free while over 3 GiB
    // remains available. Keep MemFree opt-in for reproducing pressure runs.
    uint32_t minFreeMiB = 0;
    uint32_t minAvailableMiB = 1450;
    uint32_t maxPageTablesMiB = 408;
    uint32_t maxPageTableGrowthMiB = 184;

    bool valid() const
    {
        return minFreeMiB <= INT32_MAX && minAvailableMiB <= INT32_MAX &&
            maxPageTablesMiB <= INT32_MAX && maxPageTableGrowthMiB <= INT32_MAX;
    }
};

struct LimitsUpdate {
    int32_t revision = 0;
    MemoryLimits limits{};
};

} // namespace honguo
