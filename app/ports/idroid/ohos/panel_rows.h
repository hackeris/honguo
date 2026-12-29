// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace honguo::panel {

// Optional extension on the private panel stream. The first reserved word
// of IDCU requests HGR1 packets. Other clients still get IDFB only. An HGR1
// packet contains [magic, first row, row count, sequence] and tightly packed
// RGBA rows at the width of the most recent IDFB on this connection.
inline constexpr uint32_t kFullFrame = 0x42464449; // IDFB
inline constexpr uint32_t kRows = 0x31524748; // HGR1, little endian

constexpr bool validFrame(uint32_t width, uint32_t height)
{
    return width && height && width <= 4096 && height <= 4096 && width * height <= 8294400;
}

} // namespace honguo::panel
