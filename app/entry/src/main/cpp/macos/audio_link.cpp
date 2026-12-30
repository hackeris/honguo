// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_link.h"
#include "audio_stream.h"
#include "panel_socket.h"

#include <ohaudio/native_audiostreambuilder.h>
#include <ohaudio/native_audiorenderer.h>
#ifdef HONGUO_TEST_ROOT
#include <hilog/log.h>
#endif

#include <chrono>
#include <memory>
#include <pthread.h>

namespace honguo::audio {
namespace {
using Wake = panel::PanelWake;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

struct Socket {
    int fd = -1;
    Socket() = default;
    Socket(const Socket &) = delete;
    Socket &operator=(const Socket &) = delete;

    void reset()
    {
        if (fd >= 0) close(fd);
        fd = -1;
    }
    ~Socket() { reset(); }
};

// Renderer callbacks do not own the session, or enter the guest. Keep
// the queue and callback state alive through synchronous renderer release.
class Output {
    OH_AudioRenderer *device = nullptr;
    const Wake &wake;
    const Format format;
    Queue queue;
    std::atomic<bool> failed{false};
    Focus focus;
    Idle idle;
    float gain = -1;
    bool active = false;
    Clock::time_point first{};
    Clock::time_point last{};
#ifdef HONGUO_TEST_ROOT
    std::atomic<uint64_t> delivered{0};
    std::atomic<uint64_t> nonzero{0};
    std::atomic<uint64_t> skipped{0};
    size_t incoming = 0;

    // Debug counters only. Never log or retain the guest's samples.
    size_t signalFrames(const void *buffer, size_t count) const
    {
        const auto *p = static_cast<const uint8_t *>(buffer);
        size_t result = 0;
        for (size_t i = 0; i < count; ++i) {
            unsigned any = 0;
            for (size_t b = 0; b < format.stride(); ++b) any |= *p++;
            result += any != 0;
        }
        return result;
    }
#endif

    static OH_AudioData_Callback_Result render(OH_AudioRenderer *, void *context, void *buffer, int32_t bytes)
    {
        auto &out = *static_cast<Output *>(context);
        if (!buffer || bytes <= 0) return AUDIO_DATA_CALLBACK_RESULT_INVALID;
        if (out.focus.silent()) {
            memset(buffer, 0, bytes);
            return AUDIO_DATA_CALLBACK_RESULT_VALID;
        }
        const auto read = out.queue.pull(buffer, static_cast<size_t>(bytes));
#ifdef HONGUO_TEST_ROOT
        out.delivered.fetch_add(read.frames, std::memory_order_relaxed);
        out.skipped.fetch_add(read.skipped, std::memory_order_relaxed);
        out.nonzero.fetch_add(out.signalFrames(buffer, read.frames), std::memory_order_relaxed);
#else
        (void)read;
#endif
        return AUDIO_DATA_CALLBACK_RESULT_VALID;
    }

    static void interrupt(OH_AudioRenderer *, void *context, OH_AudioInterrupt_ForceType type,
                          OH_AudioInterrupt_Hint hint)
    {
        auto &out = *static_cast<Output *>(context);
        switch (hint) {
            case AUDIOSTREAM_INTERRUPT_HINT_PAUSE:
                out.focus.set(Focus::Paused);
                break;
            case AUDIOSTREAM_INTERRUPT_HINT_RESUME:
                out.focus.clear(Focus::Paused);
                break;
            case AUDIOSTREAM_INTERRUPT_HINT_MUTE:
                out.focus.set(Focus::Muted);
                break;
            case AUDIOSTREAM_INTERRUPT_HINT_UNMUTE:
                out.focus.clear(Focus::Muted);
                break;
            case AUDIOSTREAM_INTERRUPT_HINT_STOP:
                out.focus.set(Focus::Stopped);
                break;
            case AUDIOSTREAM_INTERRUPT_HINT_DUCK:
                if (type == AUDIOSTREAM_INTERRUPT_SHARE) out.focus.set(Focus::Ducked);
                break;
            case AUDIOSTREAM_INTERRUPT_HINT_UNDUCK:
                out.focus.clear(Focus::Ducked);
                break;
            default:
                return;
        }
        out.wake.notify();
    }

    static void error(OH_AudioRenderer *, void *context, OH_AudioStream_Result)
    {
        auto &out = *static_cast<Output *>(context);
        out.failed = true;
        out.wake.notify();
    }

    bool makeDevice(bool fast)
    {
        OH_AudioStreamBuilder *b = nullptr;
        if (OH_AudioStreamBuilder_Create(&b, AUDIOSTREAM_TYPE_RENDERER) != AUDIOSTREAM_SUCCESS) return false;
        const auto encoding = format.bits == 16 ? AUDIOSTREAM_SAMPLE_S16LE : AUDIOSTREAM_SAMPLE_F32LE;
        const bool ok = OH_AudioStreamBuilder_SetSamplingRate(b, format.rate) == AUDIOSTREAM_SUCCESS &&
            OH_AudioStreamBuilder_SetChannelCount(b, format.channels) == AUDIOSTREAM_SUCCESS &&
            OH_AudioStreamBuilder_SetSampleFormat(b, encoding) == AUDIOSTREAM_SUCCESS &&
            OH_AudioStreamBuilder_SetEncodingType(b, AUDIOSTREAM_ENCODING_TYPE_RAW) == AUDIOSTREAM_SUCCESS &&
            OH_AudioStreamBuilder_SetRendererInfo(b, AUDIOSTREAM_USAGE_MUSIC) == AUDIOSTREAM_SUCCESS &&
            (!fast || OH_AudioStreamBuilder_SetLatencyMode(b, AUDIOSTREAM_LATENCY_MODE_FAST) == AUDIOSTREAM_SUCCESS) &&
            OH_AudioStreamBuilder_SetRendererWriteDataCallback(b, render, this) == AUDIOSTREAM_SUCCESS &&
            OH_AudioStreamBuilder_SetRendererInterruptCallback(b, interrupt, this) == AUDIOSTREAM_SUCCESS &&
            OH_AudioStreamBuilder_SetRendererErrorCallback(b, error, this) == AUDIOSTREAM_SUCCESS &&
            OH_AudioStreamBuilder_GenerateRenderer(b, &device) == AUDIOSTREAM_SUCCESS;
        OH_AudioStreamBuilder_Destroy(b);
        return ok && device;
    }

    void stop()
    {
        if (!active) return;
#ifdef HONGUO_TEST_ROOT
        int64_t written = -1, position = -1, stamp = -1;
        OH_AudioRenderer_GetFramesWritten(device, &written);
        OH_AudioRenderer_GetTimestamp(device, CLOCK_MONOTONIC, &position, &stamp);
        OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoSound",
            "stop frames=%{public}llu signalIn=%{public}zu signalOut=%{public}llu skipped=%{public}llu "
            "written=%{public}lld position=%{public}lld",
            static_cast<unsigned long long>(delivered.load()), incoming, static_cast<unsigned long long>(nonzero.load()),
            static_cast<unsigned long long>(skipped.load()), static_cast<long long>(written),
            static_cast<long long>(position));
#endif
        OH_AudioRenderer_Stop(device);
        active = false;
#ifdef HONGUO_TEST_ROOT
        delivered = nonzero = skipped = 0;
        incoming = 0;
#endif
    }

public:
    Output(const Wake &w, Format f) : wake(w), format(f), queue(f)
    {
        // Prepare at IDAU receipt like AudioLink. Waiting for the first
        // PCM burst can put renderer creation on the short-sound path.
        if (!makeDevice(true)) makeDevice(false);
    }
    ~Output()
    {
        stop();
        if (device) OH_AudioRenderer_Release(device);
    }

    bool push(const uint8_t *data, size_t count)
    {
        const auto now = Clock::now();
        // Like AudioLink, a permanent focus loss mutes the rest of this
        // burst. Only a new burst may try to acquire focus again.
        if (focus.has(Focus::Stopped) && now - last > 400ms) focus.clear(Focus::Stopped);
        last = now;
        if (focus.silent()) return true;
        idle.audio(now);
        if (first == Clock::time_point{}) first = now;
#ifdef HONGUO_TEST_ROOT
        incoming += signalFrames(data, count / format.stride());
#endif
        return queue.push(data, count);
    }

    // Called only by the socket reader. Reserve audio focus on first
    // sound, then stop once the last burst has drained, including a short
    // UI sound that never filled the normal 25 ms cushion.
    bool update(float volume, int &timeout, bool eof = false)
    {
        timeout = -1;
        if (failed.load()) return false;
        if (focus.silent()) {
            queue.discard();
            first = {};
            if (focus.takeFlush() && active) {
                OH_AudioStream_State state = AUDIOSTREAM_STATE_INVALID;
                OH_AudioRenderer_GetCurrentState(device, &state);
                if (state == AUDIOSTREAM_STATE_RUNNING) OH_AudioRenderer_Pause(device);
                OH_AudioRenderer_Flush(device);
                if (focus.has(Focus::Stopped) && state != AUDIOSTREAM_STATE_STOPPED)
                    OH_AudioRenderer_Stop(device);
                active = false;
            }
            return true;
        }
        const auto now = Clock::now();
        const size_t frames = queue.available();
        if (active && !frames && (eof || now - last >= 40ms)) {
            timeout = idle.drained(now);
            if (timeout > 0) return true;
            stop();
            first = {};
            timeout = -1;
        }
        if (!active) {
            if (!frames) return true;
            if (!eof && frames < format.frames(25) && now - first < 18ms) {
                timeout = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    first + 18ms - now).count()) + 1;
                return true;
            }
            if (!device && !makeDevice(true) && !makeDevice(false)) return false;
        }
        const float level = focus.has(Focus::Ducked) ? volume * .2f : volume;
        if (level != gain) {
            if (OH_AudioRenderer_SetVolume(device, level) != AUDIOSTREAM_SUCCESS) return false;
            gain = level;
        }
        if (!active) {
            if (OH_AudioRenderer_Start(device) != AUDIOSTREAM_SUCCESS) return false;
            active = true;
#ifdef HONGUO_TEST_ROOT
            OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoSound", "start rate=%{public}u channels=%{public}u "
                "bits=%{public}u queued=%{public}u", format.rate, format.channels, format.bits,
                static_cast<unsigned>(frames));
#endif
        }
        timeout = now - last >= 40ms ? 10 : 40;
        // A stalled callback must not leave an idle renderer active forever.
        return !frames || now - last < 1s;
    }
};

} // namespace

void Link::changed()
{
    ++generation;
    wake.notify();
}

void Link::foreground(bool shown)
{
    if (visible.exchange(shown) == shown) return;
#ifdef HONGUO_TEST_ROOT
    OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoSound", "foreground=%{public}d", int(shown));
#endif
    changed();
}

void Link::surface(bool present)
{
    if (attached.exchange(present) != present) changed();
}

void Link::start(const std::string &home)
{
    stop();
    running = true;
    worker = std::thread(&Link::run, this, home);
}

void Link::stop()
{
    running = false;
    changed();
    if (worker.joinable()) worker.join();
}

void Link::run(const std::string &home)
{
    pthread_setname_np(pthread_self(), "mac-speaker");
    const auto speakerPath = home + "/audio.sock";
    const auto volumePath = home + "/volume.sock";
    // The Android panel syncs the whole device's media level. Keep the
    // Mac's own gain here (the driver's initial value is 0.75). A change
    // inside the guest must not change the Pad's other applications.
    float gain = .75f;
    int retry = 80;
    while (running.load()) {
        const auto session = generation.load();
        // Android optionally hands the link to BackgroundService. No
        // such background grant here. Drop stale audio while hidden and
        // rejoin the live stream on a fresh IDAU after returning.
        if (!visible.load() || !attached.load()) {
            wake.wait(-1);
            continue;
        }
        Socket speaker;
        speaker.fd = panel::connectLocal(speakerPath);
        if (speaker.fd < 0) {
            wake.wait(-1, retry);
            retry = std::min(retry * 2, 1000);
            continue;
        }
        Format format{};
        Volume level{};
        size_t header = 0, control = 0, carry = 0;
        Socket volume;
        Clock::time_point nextVolume{};
        std::unique_ptr<Output> output;
        std::array<uint8_t, 8192> input{};
        while (running.load() && generation.load() == session) {
            if (volume.fd < 0 && Clock::now() >= nextVolume) {
                volume.fd = panel::connectLocal(volumePath);
                control = 0;
                nextVolume = Clock::now() + 1s;
            }
            int timeout = -1;
            if (output && !output->update(gain, timeout)) {
#ifdef HONGUO_TEST_ROOT
                OH_LOG_Print(LOG_APP, LOG_WARN, 0, "HonguoSound", "renderer restart");
#endif
                retry = 1000;
                break;
            }
            if (volume.fd < 0 && timeout < 0) timeout = 1000;
            const auto event = wake.wait(speaker.fd, timeout, volume.fd);
            if (event == Wake::Event::Closed || generation.load() != session) break;
            if (event == Wake::Event::Auxiliary) {
                const ssize_t n = recv(volume.fd, reinterpret_cast<uint8_t *>(&level) + control,
                                       sizeof level - control, 0);
                if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                if (n <= 0) {
                    volume.reset();
                } else if ((control += n) == sizeof level) {
                    if (level.valid()) gain = level.level;
                    control = 0;
                }
                continue;
            }
            if (event != Wake::Event::Input) continue;
            if (header < sizeof format) {
                const ssize_t n = recv(speaker.fd, reinterpret_cast<uint8_t *>(&format) + header,
                                       sizeof format - header, 0);
                if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                if (n <= 0) break;
                if ((header += n) != sizeof format) continue;
                if (!format.valid()) break;
                retry = 80;
                output = std::make_unique<Output>(wake, format);
#ifdef HONGUO_TEST_ROOT
                OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoSound", "IDAU rate=%{public}u channels=%{public}u "
                    "bits=%{public}u", format.rate, format.channels, format.bits);
#endif
                continue;
            }
            const ssize_t n = recv(speaker.fd, input.data() + carry, input.size() - carry, 0);
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
            if (n == 0) {
                // A short alert may end with the socket. Keep the final
                // complete frames through playout unless the UI detaches.
                const auto deadline = Clock::now() + 250ms;
                while (running.load() && generation.load() == session && Clock::now() < deadline &&
                       output->update(gain, timeout, true) && timeout > 0)
                    wake.wait(-1, std::min(10, timeout));
                break;
            }
            if (n < 0) break;
            const size_t bytes = carry + n;
            carry = bytes % format.stride();
            if (bytes == carry) continue;
            if (!output->push(input.data(), bytes - carry)) break;
            if (carry) memmove(input.data(), input.data() + bytes - carry, carry);
        }
        output.reset();
        speaker.reset();
        volume.reset();
        if (running.load() && generation.load() == session) wake.wait(-1, retry);
    }
}

} // namespace honguo::audio
