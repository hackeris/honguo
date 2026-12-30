// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "panel_wake.h"
#include <atomic>
#include <optional>
#include <string>
#include <thread>

namespace honguo::disk {

// Only the app process can start a NativeChildProcess. Hand each connection
// to a one-shot fwprep worker without waiting for extraction on the UI thread.
class Broker {
    std::optional<panel::PanelWake> wake;
    std::thread server;
    std::atomic<bool> active{false};

public:
    ~Broker() { stop(); }
    void start(const std::string &home);
    void stop();
};

} // namespace honguo::disk
