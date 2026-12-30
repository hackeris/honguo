// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_stream.h"
#include <cassert>
#include <cstdio>
#include <thread>

using namespace honguo::audio;

static constexpr Format stereo{0x55414449, 48000, 2, 16};

static void checkFormat()
{
    assert(stereo.valid() && stereo.stride() == 4);
    Format f{0x55414449, 8000, 1, 16};
    assert(f.valid() && f.stride() == 2);
    f.bits = 24;
    assert(!f.valid());
    f.bits = 32;
    f.channels = 2;
    f.rate = 192000;
    assert(f.valid() && f.stride() == 8);
    f.rate++;
    assert(!f.valid());
    f.rate = 48000;
    f.channels = 0;
    assert(!f.valid());
    f = stereo;
    f.magic = 0;
    assert(!f.valid());
    Volume v{0x4c564449, .5f};
    assert(v.valid());
    v.magic = 0x52564449;
    assert(v.valid());
    v.level = NAN;
    assert(!v.valid());
    v.level = -1;
    assert(!v.valid());
    v.level = 1.001f;
    assert(!v.valid());
}

static void checkFragmentation()
{
    Queue q(stereo);
    uint8_t in[] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t out[10];
    memset(out, 0xff, sizeof out);
    assert(q.push(in, 3));
    assert(q.pull(out, sizeof out).frames == 0);
    for (auto n : out) assert(!n);
    assert(q.push(in + 3, 2));
    assert(q.available() == 1);
    assert(q.pull(out, sizeof out).frames == 1 && !memcmp(in, out, 4));
    for (size_t i = 4; i < sizeof out; ++i) assert(!out[i]);
    assert(q.push(in + 5, 3));
    assert(q.pull(out, sizeof out).frames == 1 && !memcmp(in + 4, out, 4));
    assert(!q.available());
}

static void checkOverflow()
{
    Queue q(stereo);
    std::vector<uint32_t> block(stereo.frames(250));
    for (size_t i = 0; i < block.size(); ++i) block[i] = i + 1;
    const auto *p = reinterpret_cast<const uint8_t *>(block.data());
    assert(q.push(p, block.size() * sizeof(uint32_t)));
    assert(!q.push(p, 1));
    std::array<uint32_t, 960> window{};
    const auto r = q.pull(window.data(), sizeof window);
    assert(r.skipped == stereo.frames(210));
    assert(r.frames == window.size());
    const size_t end = stereo.frames(2);
    assert(window.front() > 0 && window.front() < window[1]);
    assert(window[end - 1] < block[r.skipped + end - 1]);
    assert(window[end] == block[r.skipped + end] && window.back() == block[r.skipped + r.frames - 1]);
    assert(q.available() == stereo.frames(20));
}

static void checkLatency()
{
    constexpr Format mono{0x55414449, 48000, 1, 32};
    Queue q(mono);
    std::vector<float> block(mono.frames(150), .25f);
    const auto *p = reinterpret_cast<const uint8_t *>(block.data());
    assert(q.push(p, block.size() * sizeof(float)));
    // A single startup spike recovers within 80 ms, retaining the burst.
    std::array<float, 480> out{};
    for (int i = 0; i < 15; ++i) {
        auto r = q.pull(out.data(), sizeof out);
        assert(r.frames == out.size() && !r.skipped);
        assert(out.front() == .25f && out.back() == .25f);
    }
    // A persistent backlog is trimmed at a frame boundary. The join
    // spans the ring wrap and is faded from the previous signal.
    std::fill(block.begin() + mono.frames(100), block.end(), -.25f);
    assert(q.push(p, block.size() * sizeof(float)));
    std::fill(block.begin(), block.end(), -.25f);
    for (int i = 0; i < 8; ++i) {
        assert(!q.pull(out.data(), sizeof out).skipped);
        assert(q.push(p, sizeof out));
    }
    auto r = q.pull(out.data(), sizeof out);
    assert(r.skipped == mono.frames(110));
    assert(out.front() < .25f && out.front() > -.25f);
    // The retained frames now come from the appended 80 ms.
    assert(out.back() == -.25f && out[96] == -.25f);
}

static void checkInterrupt()
{
    Focus focus;
    focus.set(Focus::Paused);
    focus.set(Focus::Muted);
    focus.set(Focus::Ducked);
    assert(focus.silent() && focus.takeFlush() && !focus.takeFlush());
    focus.clear(Focus::Paused);
    assert(focus.silent());
    focus.clear(Focus::Muted);
    assert(!focus.silent() && focus.has(Focus::Ducked));
    focus.set(Focus::Stopped);
    focus.clear(Focus::Ducked);
    focus.clear(Focus::Paused);
    assert(focus.silent() && focus.has(Focus::Stopped));
    focus.clear(Focus::Stopped);
    assert(focus.silent() && focus.takeFlush() && !focus.silent());

    Queue q(stereo);
    const uint32_t old[] = {3, 4, 5, 6}, fresh[] = {7, 8};
    uint32_t out[4];
    assert(q.push(reinterpret_cast<const uint8_t *>(old), sizeof old));
    q.discard();
    assert(!q.available());
    assert(q.push(reinterpret_cast<const uint8_t *>(fresh), sizeof fresh));
    assert(q.available() == 2 && q.pull(out, sizeof out).frames == 2);
    assert(!memcmp(out, fresh, sizeof fresh) && !out[2] && !out[3]);
}

static void checkIdle()
{
    using namespace std::chrono_literals;
    Idle idle;
    auto now = std::chrono::steady_clock::time_point{};
    idle.audio(now);
    assert(idle.drained(now + 50ms) == 100);
    assert(idle.drained(now + 119ms) == 31);
    idle.audio(now + 135ms);
    assert(idle.drained(now + 180ms) == 200);
    assert(idle.drained(now + 380ms) == 0);
    idle.audio(now + 1270ms);
    assert(idle.drained(now + 1340ms) == 400);
    idle.audio(now + 1350ms);
    idle.audio(now + 6350ms);
    assert(idle.drained(now + 6400ms) == 200);
    assert(idle.drained(now + 6600ms) == 0);
    idle.audio(now + 10s);
    assert(idle.drained(now + 11s) == 100);
}

static void checkConcurrent()
{
    Queue q(stereo);
    std::atomic<bool> finished{false};
    constexpr unsigned total = 200000;
    std::thread writer([&] {
        for (uint32_t i = 1; i <= total; ++i) {
            while (q.available() > 1024) std::this_thread::yield();
            const auto *p = reinterpret_cast<const uint8_t *>(&i);
            const auto part = i & 3;
            assert(q.push(p, part));
            assert(q.push(p + part, sizeof i - part));
        }
        finished = true;
    });
    std::array<uint32_t, 137> out;
    unsigned next = 1;
    while (!finished || q.available()) {
        auto r = q.pull(out.data(), sizeof out);
        assert(!r.skipped);
        for (size_t i = 0; i < r.frames; ++i) assert(out[i] == next++);
        for (size_t i = r.frames; i < out.size(); ++i) assert(!out[i]);
    }
    writer.join();
    assert(next == total + 1);
}

int main()
{
    checkFormat();
    checkFragmentation();
    checkOverflow();
    checkLatency();
    checkInterrupt();
    checkIdle();
    checkConcurrent();
    puts("IDAU audio: format, gain, split frames, focus, idle, silence, drop and concurrent wraparound OK");
}
