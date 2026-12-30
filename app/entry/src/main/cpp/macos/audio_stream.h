// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace honguo::audio {

// kernel/hostlink.h sends IDAU once per connection, then an unframed
// stream. Both the Mac driver and the OHOS target are little endian.
struct Format {
    uint32_t magic{}, rate{}, channels{}, bits{};
    bool valid() const
    {
        return magic == 0x55414449 && rate >= 8000 && rate <= 192000 &&
            (channels == 1 || channels == 2) && (bits == 16 || bits == 32);
    }
    size_t stride() const { return channels * (bits / 8); }
    size_t frames(size_t milliseconds) const { return rate * milliseconds / 1000; }
};
static_assert(sizeof(Format) == 16);

struct Volume {
    uint32_t magic{};
    float level{};
    bool valid() const
    {
        // IDVR replays the last IDVL. The application keeps its own
        // gain, so it accepts both without changing device-wide volume.
        return (magic == 0x4c564449 || magic == 0x52564449) &&
            std::isfinite(level) && level >= 0.0f && level <= 1.0f;
    }
};
static_assert(sizeof(Volume) == 8);

// Mirror AudioIdlePolicy's 100..400 ms hold. OHAudio pulls silence
// from render() while held, so there is no separate silence writer.
class Idle {
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Ms = std::chrono::milliseconds;
    Ms window{100};
    Time since{}, deadline{}, stopped{};
    bool holding = false;
    bool playing = false;
    bool restart = false;

public:
    void audio(Time now)
    {
        if (holding || restart) {
            window = holding || now - stopped <= Ms(2000) ? std::min(window * 2, Ms(400)) : Ms(100);
            holding = restart = playing = false;
        }
        if (!playing) {
            playing = true;
            since = now;
        } else if (now - since >= Ms(5000)) {
            window = std::max(Ms(100), window / 2);
            since = now;
        }
    }

    // A stale timeout or a volume update cannot extend the hold.
    int drained(Time now)
    {
        if (!holding) {
            deadline = now + window;
            holding = true;
        }
        if (now >= deadline) {
            holding = playing = false;
            stopped = now;
            restart = true;
            return 0;
        }
        return static_cast<int>(std::chrono::ceil<Ms>(deadline - now).count());
    }
};

// Interrupt hints can overlap. Keep a latched flush even if the matching
// resume arrives before the socket reader has observed the interruption.
class Focus {
    static constexpr unsigned reset = 1u << 4;
    std::atomic<unsigned> state{0};

public:
    enum Flag : unsigned { Paused = 1, Muted = 2, Stopped = 4, Ducked = 8 };

    void set(Flag flag) { state.fetch_or(flag | (flag == Ducked ? 0u : reset)); }
    void clear(Flag flag) { state.fetch_and(~static_cast<unsigned>(flag)); }
    bool takeFlush() { return (state.fetch_and(~reset) & reset) != 0; }
    bool has(Flag flag) const { return state.load() & flag; }
    bool silent() const { return state.load() & (Paused | Muted | Stopped | reset); }
};

// The socket reader and the OHAudio callback are single producer / single
// consumer. The callback never locks, allocates, waits for I/O or logs.
// Publish bytes, consume complete frames. A split frame stays queued.
class Queue {
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    const Format format;
    const size_t stride;
    // Owned by the consumer alone.
    size_t behind = 0;
    bool silence = true;
    std::vector<uint8_t> data;
    std::atomic<uint64_t> discardUntil{0};
    alignas(64) std::atomic<uint64_t> head{0};
    alignas(64) std::atomic<uint64_t> tail{0};

    // AudioCatchUp overlaps the old and new signal for up to two ms.
    // The output and the ring need not have any particular alignment.
    template<typename T>
    void join(uint8_t *dst, uint64_t old, size_t count) const
    {
        for (size_t i = 0; i < count; ++i) {
            const float mix = static_cast<float>(i + 1) / (count + 1);
            const size_t frame = (old + i * stride) % data.size();
            for (size_t c = 0; c < stride; c += sizeof(T)) {
                T left{}, right{};
                if (!silence) memcpy(&left, data.data() + frame + c, sizeof(T));
                auto *p = dst + i * stride + c;
                memcpy(&right, p, sizeof(T));
                const float value = left * (1 - mix) + right * mix;
                if constexpr (sizeof(T) == 2) right = static_cast<T>(std::round(value));
                else right = value;
                memcpy(p, &right, sizeof(T));
            }
        }
    }

public:
    explicit Queue(Format f) : format(f), stride(f.stride()),
        data(std::max<size_t>(16384, f.frames(250) * stride)) {}

    size_t available() const
    {
        const uint64_t end = tail.load(std::memory_order_acquire);
        const uint64_t begin = head.load(std::memory_order_acquire);
        const uint64_t start = std::max(begin, discardUntil.load(std::memory_order_acquire));
        return end > start ? (end - start) / stride : 0;
    }

    // If the output device stalled for longer than the ring, restart
    // the stream at a fresh IDAU boundary. Never overwrite unread samples.
    bool push(const uint8_t *source, size_t count)
    {
        const uint64_t end = tail.load(std::memory_order_relaxed);
        if (count > data.size() - (end - head.load(std::memory_order_acquire))) return false;
        const size_t start = end % data.size();
        const size_t first = std::min(count, data.size() - start);
        memcpy(data.data() + start, source, first);
        if (first < count) memcpy(data.data(), source + first, count - first);
        tail.store(end + count, std::memory_order_release);
        return true;
    }

    // Only the callback advances head. The socket reader can mark sound
    // queued before an interruption as stale without touching head.
    void discard()
    {
        const uint64_t end = tail.load(std::memory_order_relaxed);
        discardUntil.store(end - end % stride, std::memory_order_release);
    }

    struct Read {
        size_t frames;
        size_t skipped;
    };

    Read pull(void *output, size_t bytes)
    {
        uint64_t begin = head.load(std::memory_order_relaxed);
        const uint64_t discard = discardUntil.load(std::memory_order_acquire);
        if (discard > begin) {
            begin = discard;
            behind = 0;
            silence = true;
        }
        const size_t queued = (tail.load(std::memory_order_acquire) - begin) / stride;
        const size_t needed = bytes / stride;
        // AudioLink keeps a 25 ms cushion plus 15 ms after a catch-up.
        // OHAudio can briefly start callbacks late. Give that spike up to
        // 80 ms to clear before dropping a short alert. Still catch up
        // immediately at hostlink's 200 ms lag bound, before overflow.
        behind = queued > format.frames(120) ? behind + needed : 0;
        const bool stalled = queued >= format.frames(200) || behind > format.frames(80);
        const size_t keep = std::max(needed, format.frames(40));
        const size_t skipped = needed && stalled && queued > keep ? queued - keep : 0;
        const auto old = begin;
        begin += skipped * stride;
        const size_t frames = std::min(needed, queued - skipped);
        const size_t count = frames * stride;
        const size_t start = begin % data.size();
        const size_t first = std::min(count, data.size() - start);
        auto *dst = static_cast<uint8_t *>(output);
        if (first) memcpy(dst, data.data() + start, first);
        if (count > first) memcpy(dst + first, data.data(), count - first);
        if (skipped) {
            const size_t overlap = std::min({frames, skipped, format.frames(2)});
            if (format.bits == 16) join<int16_t>(dst, old, overlap);
            else join<float>(dst, old, overlap);
            behind = 0;
        }
        if (count < bytes) memset(dst + count, 0, bytes - count);
        silence = frames < needed;
        head.store(begin + count, std::memory_order_release);
        return {frames, skipped};
    }
};

} // namespace honguo::audio
