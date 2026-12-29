// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "display_pace.hpp"
#include "display_link.h"
#include "swap_images.hpp"

// The Android display relay is optional in gpu-host. No instance of this
// interface is created on OHOS. Host runs in its existing no-relay mode,
// so ikernel reads the IOSurface through its panel link.
class DisplayOut {
public:
    using Shown = idroid::gpulink::Shown;
    virtual void set_release_callback(DisplayPace::ReleaseFn, void *, DisplayPace::AdmitFn) = 0;
    virtual void set_showing_callback(void (*)(void *, bool, bool), void *) = 0;
    virtual bool defer_release(uint64_t, uint64_t, uint64_t) = 0;
    virtual int take_shown(Shown *, int, uint64_t, unsigned) = 0;
    virtual void begin_unname(uint64_t) = 0;
    virtual void end_unname(uint64_t) = 0;
    virtual void hide() = 0;
    virtual bool showing() const = 0;
    virtual bool defers_color() const = 0;
    virtual bool wait_until_showing(std::chrono::milliseconds, bool *) = 0;
    virtual int64_t display_period_ns() const = 0;
    virtual void note_presented(uint32_t, uint64_t, const DisplayColorState &) = 0;
    virtual void forget_presented(uint32_t) = 0;
    virtual void note_drawn(uint32_t) = 0;
};
