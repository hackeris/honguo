// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace honguo::downloads {

inline constexpr char kExtractor[] = "libhonguo_installer.so:RunHonguoExtractor";

// UTF-8 basename plus the identity displayed by the Downloads view. The
// child pins Downloads itself. Never take a destination or a command line.
struct ExtractRequest {
    char name[256]{};
    char identity[128]{};
};

// Blocking, used only on an async worker. Zero or a positive errno.
int extractApps(std::string files, const std::string &name, const std::string &identity);

} // namespace honguo::downloads
