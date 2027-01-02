// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "display_gate.hpp"
#include "display_link.h"
#include "display_pace.hpp"
#include "gpu_link.h"
#include "swap_images.hpp"
#include <condition_variable>
#include <deque>
#ifdef HONGUO_TEST_ROOT
#include <cstdio>
#endif

extern "C" bool honguo_window_available();

// The OHOS window lives in the reims renderer. This is the iDroid
// presenter-side bookkeeping for that window, with untimed feedback
// until its Vulkan WSI can report when a frame actually reached the screen.
class DisplayOut {
public:
    using Shown = idroid::gpulink::Shown;
    using ShowingFn = void (*)(void *, bool, bool);
    using NotifyFn = void (*)(bool);

    explicit DisplayOut(NotifyFn notify) : notify_(notify) {}

    void visible(bool visible)
    {
        gate_.set_state(visible ? DisplayGate::State::kShowing : DisplayGate::State::kHidden);
        if (!visible) hide();
    }

    bool showing() const { return gate_.showing() && honguo_window_available(); }

    bool wait_until_showing(std::chrono::milliseconds timeout, bool *hidden)
    {
        return gate_.wait_until_showing(timeout, hidden) && honguo_window_available();
    }

    // Keep the guest's negotiated period and its normal color path. The
    // first OHOS backend has no compositor timing or color-matrix feedback.
    int64_t display_period_ns() const { return 0; }
    bool defers_color() const { return false; }
    void set_showing_callback(ShowingFn, void *) {}
    void set_release_callback(DisplayPace::ReleaseFn, void *, DisplayPace::AdmitFn) {}
    bool defer_release(uint64_t, uint64_t, uint64_t) { return false; }
    void begin_unname(uint64_t) {}
    void end_unname(uint64_t) {}

    void note_presented(uint32_t, uint64_t, const DisplayColorState &) {}

    void forget_presented(uint32_t) { hide(); }

    void note_drawn(uint32_t swap)
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (!showing()) return;
        if (!shown_) {
            shown_ = true;
            notify_(true);
        }
#ifdef HONGUO_TEST_ROOT
        const auto now = std::chrono::steady_clock::now();
        ++frames_;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - since_);
        if (elapsed.count() >= 1000) {
            const auto wall = std::chrono::system_clock::now().time_since_epoch();
            std::fprintf(stderr, "ohos-present ms=%lld frames=%u periodMs=%lld monoNs=%lld\n",
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    wall).count()), frames_, static_cast<long long>(elapsed.count()),
                static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                    now.time_since_epoch()).count()));
            since_ = now;
            frames_ = 0;
        }
#endif
        if (!swap) return;
        if (completed_.size() == idroid::gpulink::kShownMax) completed_.pop_front();
        completed_.push_back({swap, 0, 0});
        changed_.notify_one();
    }

    void hide()
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (!shown_) return;
        shown_ = false;
        notify_(false);
    }

    int take_shown(Shown *out, int capacity, uint64_t timeoutMs, unsigned)
    {
        std::unique_lock<std::mutex> hold(lock_);
        changed_.wait_for(hold, std::chrono::milliseconds(timeoutMs), [&] { return !completed_.empty(); });
        int count = 0;
        while (count < capacity && !completed_.empty()) {
            out[count++] = completed_.front();
            completed_.pop_front();
        }
        return count;
    }

private:
    DisplayGate gate_;
    std::mutex lock_;
    std::condition_variable changed_;
    std::deque<Shown> completed_;
    bool shown_ = false;
    NotifyFn notify_;
#ifdef HONGUO_TEST_ROOT
    std::chrono::steady_clock::time_point since_ = std::chrono::steady_clock::now();
    unsigned frames_ = 0;
#endif
};
