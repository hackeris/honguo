// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "panel_wake.h"
#include <atomic>
#include <string>
#include <thread>

namespace honguo::audio {

// A session belongs to the UI process. The guest panel and the audio
// server can disconnect independently. Never block rendering on sound.
class Link {
    panel::PanelWake wake;
    std::atomic<bool> running{false};
    std::atomic<bool> visible{false};
    std::atomic<bool> attached{false};
    std::atomic<unsigned> generation{0};
    std::thread worker;

    void changed();
    void run(const std::string &home);

public:
    ~Link() { stop(); }
    void start(const std::string &home);
    void stop();
    void foreground(bool shown);
    void surface(bool present);
};

} // namespace honguo::audio
