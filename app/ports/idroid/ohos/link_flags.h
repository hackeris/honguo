// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace honguo::links {

// Default display flags for guest link records with no explicit BSD flags.
uint32_t defaultFlags(const char *root, size_t length, const char *path, int fd);

} // namespace honguo::links
