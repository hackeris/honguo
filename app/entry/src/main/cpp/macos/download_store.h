// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace honguo::downloads {

struct Entry {
    std::string name;
    std::string identity;
    bool folder = false;
    bool transferable = false;
    int64_t size = 0;
    int64_t modified = 0;
};

enum class Action { List, Import, Export, MakeFolder, Rename, Remove };

struct Request {
    Action action = Action::List;
    std::string folder; // Empty for Downloads, otherwise a relative path.
    std::string name;
    std::string identity;
    std::string newName;
    int fd = -1; // Borrowed picker descriptor. No external paths are accepted.
};

struct Result {
    std::string name;
    std::vector<Entry> entries;
    unsigned skipped = 0;
};

// Blocking. Run on an async worker. Returns zero or a positive errno.
int perform(const std::string &filesDir, const Request &request, Result &result);

} // namespace honguo::downloads
