// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.h"
#include "aqua.h"
#include "audio_link.h"
#include "disk_broker.h"
#include "panel_window.h"
#include "panel_socket.h"
#include "panel_wake.h"
#include <atomic>
#include <charconv>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#ifdef HONGUO_TEST_ROOT
#include <algorithm>
#include <chrono>
#include <hilog/log.h>
#include <pthread.h>
#endif

namespace honguo::panel {
namespace {

std::atomic<uint64_t> surfaceId{0};
std::atomic<unsigned> revision{0};
std::atomic<int> lastError{0};
std::atomic<uint32_t> presented{0};
std::atomic<uint32_t> panelSize{0};
uint32_t connection = 0;
std::atomic<uint32_t> firstVariedFrame{0};
std::atomic<bool> running{false};
std::atomic<bool> visible{false};
std::mutex channel;
int socketFd = -1;
HeldInput held;
uint64_t lastSample = 0;
std::string aquaPath;
UnicodeSource inputSource;

std::atomic<bool> cursorOverlay{false};
std::mutex cursorMutex;
struct CursorSnapshot {
    bool visible = false;
    int x = 0, y = 0;
    uint32_t w = 0, h = 0, pw = 0, ph = 0;
    uint64_t imageRev = 0, posRev = 0;
    uint32_t imgW = 0, imgH = 0;
    std::vector<uint8_t> pixels;
};
CursorSnapshot cursorState;

void publishCursor(const Decoder &decoder, uint64_t &seenImg, uint64_t &seenPos)
{
    const uint64_t imgRev = decoder.cursorImageRevision();
    const uint64_t posRev = decoder.cursorPosRevision();
    if (imgRev == seenImg && posRev == seenPos) return;
    std::lock_guard lock(cursorMutex);
    cursorState.visible = decoder.cursorVisible();
    cursorState.x = decoder.cursorX();
    cursorState.y = decoder.cursorY();
    cursorState.w = decoder.cursorW();
    cursorState.h = decoder.cursorH();
    cursorState.pw = decoder.cursorPanelW();
    cursorState.ph = decoder.cursorPanelH();
    cursorState.posRev = posRev;
    if (imgRev != seenImg) {
        const auto &bmp = decoder.cursorBitmap();
        cursorState.imgW = bmp.width;
        cursorState.imgH = bmp.height;
        cursorState.pixels = bmp.pixels;
        cursorState.imageRev = imgRev;
        seenImg = imgRev;
    }
    seenPos = posRev;
}

struct Worker {
    // Owned for the entire thread lifetime. Guard allocation, destruction
    // and notifications from the surface callback with channel.
    std::optional<PanelWake> wake;
    audio::Link sound;
    disk::Broker disks;
    std::thread thread;
    ~Worker() { stop(); }
};
Worker worker;

#ifdef HONGUO_TEST_ROOT
struct FrameTiming {
    using Clock = std::chrono::steady_clock;
    using Micros = std::chrono::microseconds;

    Clock::time_point start = Clock::now();
    Clock::time_point lastFrame{};
    uint32_t decoded = 0, presented = 0, failed = 0;
    Micros receiveTime{}, presentTime{}, longestPresent{}, longestGap{};

    void received(Clock::time_point before, uint32_t frames)
    {
        const auto now = Clock::now();
        receiveTime += std::chrono::duration_cast<Micros>(now - before);
        if (frames) {
            decoded += frames;
            if (lastFrame != Clock::time_point{})
                longestGap = std::max(longestGap, std::chrono::duration_cast<Micros>(now - lastFrame));
            lastFrame = now;
        }
    }

    void flushed(Clock::time_point before, int error)
    {
        const auto now = Clock::now();
        const auto duration = std::chrono::duration_cast<Micros>(now - before);
        presentTime += duration;
        longestPresent = std::max(longestPresent, duration);
        if (error) ++failed;
        else ++presented;
        if (now - start < std::chrono::seconds(2)) return;

        const auto time = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
        const auto period = std::chrono::duration_cast<Micros>(now - start);
        OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoPanel",
            "ms=%{public}lld periodUs=%{public}lld decoded=%{public}u presented=%{public}u failed=%{public}u "
            "receiveUs=%{public}lld presentUs=%{public}lld maxPresentUs=%{public}lld maxFrameGapUs=%{public}lld",
            static_cast<long long>(time.count()), static_cast<long long>(period.count()),
            decoded, presented, failed, static_cast<long long>(receiveTime.count()),
            static_cast<long long>(presentTime.count()), static_cast<long long>(longestPresent.count()),
            static_cast<long long>(longestGap.count()));
        *this = {now, lastFrame};
    }
};
#endif

void receive(int fd, const PanelWake &wake)
{
    Decoder decoder;
    Window window;
    unsigned seen = 0;
    uint64_t seenCursorImg = 0, seenCursorPos = 0;
    {
        std::lock_guard lock(cursorMutex);
        cursorState = {};
    }
#ifdef HONGUO_TEST_ROOT
    uint32_t checked = 0;
    FrameTiming timing;
#endif
    while (running.load() && visible.load()) {
        const unsigned now = revision.load();
        if (seen != now) {
            seen = now;
            window.release();
            decoder.dirty = true;
        }
        const uint64_t id = surfaceId.load();
        if (id && decoder.dirty && decoder.frames) {
#ifdef HONGUO_TEST_ROOT
            const auto before = FrameTiming::Clock::now();
#endif
            int rc = window.present(id, decoder);
            lastError.store(rc);
#ifdef HONGUO_TEST_ROOT
            timing.flushed(before, rc);
#endif
            if (!rc) {
#ifdef HONGUO_TEST_ROOT
                if (!firstVariedFrame.load() && decoder.power && decoder.frames != checked) {
                    checked = decoder.frames;
                    if (decoder.hasColorVariation()) firstVariedFrame.store(decoder.frames);
                }
#endif
                panelSize.store((decoder.frame.width << 16) | decoder.frame.height);
                presented.store(decoder.frames);
                decoder.dirty = false;
            }
        }
        const bool retry = id && decoder.dirty && decoder.frames;
        const auto event = wake.wait(fd, retry ? 16 : -1);
        if (!running.load() || !visible.load() || event == PanelWake::Event::Closed) break;
        if (event != PanelWake::Event::Input) continue;
#ifdef HONGUO_TEST_ROOT
        const auto before = FrameTiming::Clock::now();
        const auto frames = decoder.frames;
#endif
        const int rc = readPanel(fd, decoder);
        if (!rc && cursorOverlay.load()) publishCursor(decoder, seenCursorImg, seenCursorPos);
#ifdef HONGUO_TEST_ROOT
        timing.received(before, decoder.frames - frames);
#endif
        if (rc) {
            if (rc != -EPIPE && visible.load()) lastError.store(rc);
            break;
        }
    }
    window.discardBuffers();
}

void listenPanel(std::string path, const PanelWake &wake)
{
#ifdef HONGUO_TEST_ROOT
    pthread_setname_np(pthread_self(), "mac-panel");
#endif
    while (running.load()) {
        if (!visible.load()) {
            wake.wait(-1);
            continue;
        }
        int fd = connectPanel(path);
        if (fd >= 0) {
            {
                std::lock_guard guard(channel);
                // Visibility can change during the socket handshake.
                if (!running.load() || !visible.load()) {
                    close(fd);
                    continue;
                }
                socketFd = fd;
                held = {};
                lastSample = 0;
                ++connection;
                panelSize.store(0);
                presented.store(0);
                firstVariedFrame.store(0);
                lastError.store(0);
            }
            receive(fd, wake);
            std::lock_guard guard(channel);
            inputSource.reset();
            socketFd = -1;
            close(fd);
        } else if (fd != -ENOENT && fd != -ECONNREFUSED && fd != -EAGAIN) {
            lastError.store(fd);
        }
        const int step = wake.available() ? 160 : 32;
        for (int elapsed = 0; elapsed < 160 && running.load(); elapsed += step) {
            if (wake.wait(-1, step) != PanelWake::Event::Timeout) break;
        }
    }
}

napi_value result(napi_env env, int code)
{
    napi_value number;
    return napi_create_int32(env, code, &number) == napi_ok ? number : nullptr;
}

} // namespace

void start(const std::string &home)
{
    stop();
    panelSize.store(0);
    lastError.store(0);
    presented.store(0);
    firstVariedFrame.store(0);
    std::lock_guard guard(channel);
    aquaPath = home + "/root/Users/darwin/Library/.idroid-input";
    worker.wake.emplace();
    running.store(true);
    worker.thread = std::thread(listenPanel, home + "/panel.sock", std::cref(*worker.wake));
    worker.sound.start(home);
    worker.disks.start(home);
}

void stop()
{
    running.store(false);
    if (!worker.thread.joinable()) return;
    worker.wake->notify();
    worker.sound.stop();
    worker.disks.stop();
    worker.thread.join();
    std::lock_guard guard(channel);
    worker.wake.reset();
}

void status(napi_env env, napi_value target, uint32_t initialWidth, uint32_t initialHeight)
{
    std::lock_guard guard(channel);
    napi_value connected, frames, varied;
    napi_get_boolean(env, socketFd >= 0, &connected);
    napi_create_uint32(env, presented.load(), &frames);
    napi_create_uint32(env, firstVariedFrame.load(), &varied);
    napi_set_named_property(env, target, "connected", connected);
    napi_set_named_property(env, target, "frames", frames);
    const auto dimensions = panelSize.load();
    napi_set_named_property(env, target, "panelWidth", result(env, dimensions ? dimensions >> 16 : initialWidth));
    napi_set_named_property(env, target, "panelHeight", result(env, dimensions ? dimensions & 65535 : initialHeight));
    napi_set_named_property(env, target, "panelConnection", result(env, static_cast<int32_t>(connection)));
    napi_set_named_property(env, target, "firstVariedFrame", varied);
    napi_set_named_property(env, target, "displayError", result(env, lastError.load()));
}

bool isVisible()
{
    return visible.load();
}

void foreground(bool shown)
{
    worker.sound.foreground(shown);
    std::lock_guard guard(channel);
    if (visible.exchange(shown) == shown) return;
    // iDroid retires its panel link on backgrounding. Closing our link
    // releases held input, signals guest panel visibility, and makes
    // the next connection deliver a complete picture on return.
    if (!shown && socketFd >= 0) shutdown(socketFd, SHUT_RDWR);
    if (worker.wake) worker.wake->notify();
}

std::optional<SurfaceUpdate> readSurface(napi_env env, napi_callback_info info)
{
    napi_value values[2];
    size_t count = 2, length;
    char text[24];
    bool attached;
    if (napi_get_cb_info(env, info, &count, values, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_string_utf8(env, values[0], text, sizeof text, &length) != napi_ok ||
        !length || length >= sizeof text - 1 ||
        napi_get_value_bool(env, values[1], &attached) != napi_ok) return {};
    uint64_t id = 0;
    const auto parsed = std::from_chars(text, text + length, id);
    if (parsed.ec != std::errc{} || parsed.ptr != text + length || !id) return {};
    return SurfaceUpdate{id, attached};
}

napi_value surface(napi_env env, napi_callback_info info)
{
    const auto update = readSurface(env, info);
    if (!update) return result(env, -EINVAL);
    auto [id, attached] = *update;
    if (attached) surfaceId.store(id);
    else if (!surfaceId.compare_exchange_strong(id, 0)) return result(env, 0);
    worker.sound.surface(attached);
    revision.fetch_add(1);
    std::lock_guard guard(channel);
    if (worker.wake) worker.wake->notify();
    return result(env, 0);
}

napi_value event(napi_env env, napi_callback_info info)
{
    napi_value values[7];
    size_t count = 7;
    int32_t kind;
    int64_t ns = 0;
    uint32_t a, b, expected = 0;
    double x, y;
    Packet packet;
    if (napi_get_cb_info(env, info, &count, values, nullptr, nullptr) != napi_ok || count < 5 ||
        napi_get_value_int32(env, values[0], &kind) != napi_ok ||
        napi_get_value_uint32(env, values[1], &a) != napi_ok ||
        napi_get_value_uint32(env, values[2], &b) != napi_ok ||
        napi_get_value_double(env, values[3], &x) != napi_ok ||
        napi_get_value_double(env, values[4], &y) != napi_ok ||
        (count >= 6 && (napi_get_value_int64(env, values[5], &ns) != napi_ok || ns < 0)) ||
        (count >= 7 && napi_get_value_uint32(env, values[6], &expected) != napi_ok) ||
        (kind != Stroke && kind != Unicode && kind != Release && !input(packet, kind, a, b, x, y))) return result(env, -EINVAL);
    std::lock_guard guard(channel);
    if (socketFd < 0) return result(env, -ENOTCONN);
    if (count >= 7 && expected != connection) return result(env, -ESTALE);
    if (kind == Release) {
        if (count < 7 || a || b) return result(env, -EINVAL);
        if (held.release([&](const Packet &p) { return sendInput(socketFd, &p, 1, ns, lastSample); }))
            return result(env, 0);
        shutdown(socketFd, SHUT_RDWR);
        return result(env, -EPIPE);
    }
    KeyStroke stroke;
    if (kind == Stroke && !stroke.build(a, b, held.keys)) return result(env, -EINVAL);
    if (kind == Unicode) {
        if (count < 7 || !inputSource.active()) return result(env, -ENOTCONN);
        if (b || !stroke.unicode(a, held.keys)) return result(env, -EINVAL);
    }
    const Packet *events = stroke.count ? stroke.events.data() : &packet;
    if (!sendInput(socketFd, events, stroke.count ? stroke.count : 1, ns, lastSample)) {
        // Reconnect on back pressure. The server releases the old contacts,
        // buttons and modifiers instead of losing only a key-up.
        shutdown(socketFd, SHUT_RDWR);
        return result(env, -EPIPE);
    }
    if (!stroke.count) held.sent(packet);
    return result(env, 0);
}

enum class Command { Menu, Get, Put, Unicode };

static napi_value aquaQuery(napi_env env, napi_callback_info info, Command command)
{
    struct Query {
        napi_async_work work{};
        napi_deferred deferred{};
        uint32_t expected = 0;
        uint64_t ticket = 0;
        Command command = Command::Menu;
        int reply = 0;
        std::u16string text;
    };
    auto query = std::make_unique<Query>();
    napi_value args[3], promise, label;
    size_t count = 3;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok ||
        !count || count > (command == Command::Get ? 2u : 1u) ||
        napi_get_value_uint32(env, args[0], &query->expected) != napi_ok) return nullptr;
    query->command = command;
    if (command == Command::Menu) query->reply = -1;
    if (command == Command::Get) {
        query->command = count == 1 ? Command::Get : Command::Put;
        if (count == 2) {
            size_t length;
            if (napi_get_value_string_utf16(env, args[1], nullptr, 0, &length) != napi_ok) return nullptr;
            if (length > Aqua::textLimit) {
                query->reply = -1;
            } else {
                query->text.resize(length);
                size_t read;
                if (napi_get_value_string_utf16(env, args[1], query->text.data(), length + 1, &read) != napi_ok ||
                    read != length) return nullptr;
            }
        }
    }
    const char *name = command == Command::Menu ? "HonguoMenu" :
                       command == Command::Unicode ? "HonguoInputSource" : "HonguoClipboard";
    if (napi_create_string_utf8(env, name, NAPI_AUTO_LENGTH, &label) != napi_ok ||
        napi_create_promise(env, &query->deferred, &promise) != napi_ok) return nullptr;
    if (command == Command::Unicode) {
        std::lock_guard guard(channel);
        if (socketFd >= 0 && connection == query->expected) query->ticket = inputSource.reset();
    }
    auto execute = [](napi_env, void *data) {
        auto &q = *static_cast<Query *>(data);
        if (q.command == Command::Put && q.text.empty()) return;
        std::shared_ptr<Aqua> agent;
        {
            // Pin the peer with a nonblocking connect before a session can
            // reuse the path. Never hold the panel lock across a reply.
            std::lock_guard guard(channel);
            if (socketFd < 0 || connection != q.expected) return;
            if (q.command == Command::Unicode) {
                agent = inputSource.connect(q.ticket, aquaPath);
                if (!agent) return;
            } else {
                agent = std::make_shared<Aqua>(aquaPath, q.command == Command::Menu ? 250 : 3000);
            }
        }
        switch (q.command) {
            case Command::Menu: q.reply = agent->menuHeight(); break;
            case Command::Get: q.reply = agent->getText(q.text); break;
            case Command::Put: q.reply = agent->putText(q.text); break;
            case Command::Unicode: q.reply = agent->beginUnicode(); break;
        }
    };
    auto complete = [](napi_env env, napi_status status, void *data) {
        std::unique_ptr<Query> q(static_cast<Query *>(data));
        if (q->work) napi_delete_async_work(env, q->work);
        {
            std::lock_guard guard(channel);
            if (status != napi_ok || socketFd < 0 || connection != q->expected)
                q->reply = q->command == Command::Menu ? -1 : 0;
            if (q->command == Command::Unicode)
                q->reply = inputSource.confirm(q->ticket, q->reply != 0);
        }
        napi_value value = nullptr;
        if (q->command == Command::Get && q->reply > 0 &&
            napi_create_string_utf16(env, q->text.data(), q->text.size(), &value) != napi_ok) {
            value = nullptr;
            q->reply = 0;
        }
        napi_resolve_deferred(env, q->deferred, value ? value : result(env, q->reply));
    };
    if (napi_create_async_work(env, nullptr, label, execute, complete, query.get(), &query->work) != napi_ok ||
        napi_queue_async_work(env, query->work) != napi_ok) {
        complete(env, napi_generic_failure, query.release());
    } else {
        query.release();
    }
    return promise;
}

napi_value menuHeight(napi_env env, napi_callback_info info) { return aquaQuery(env, info, Command::Menu); }
napi_value clipboard(napi_env env, napi_callback_info info) { return aquaQuery(env, info, Command::Get); }
napi_value beginUnicode(napi_env env, napi_callback_info info) { return aquaQuery(env, info, Command::Unicode); }

napi_value unicodeState(napi_env env, napi_callback_info info)
{
    napi_value args[2];
    size_t count = 2;
    uint32_t expected;
    bool close;
    if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_uint32(env, args[0], &expected) != napi_ok ||
        napi_get_value_bool(env, args[1], &close) != napi_ok) return nullptr;
    std::lock_guard guard(channel);
    if (socketFd < 0 || expected != connection) return result(env, 0);
    if (close) inputSource.reset();
    return result(env, inputSource.active() ? 1 : 0);
}

void setCursorOverlay(bool enable)
{
    cursorOverlay.store(enable);
}

napi_value cursor(napi_env env, napi_callback_info info)
{
    napi_value arg;
    size_t count = 1;
    int64_t lastImg = 0;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) == napi_ok && count >= 1) {
        napi_get_value_int64(env, arg, &lastImg);
    }
    napi_value out;
    if (napi_create_object(env, &out) != napi_ok) return nullptr;
    std::lock_guard lock(cursorMutex);
    const bool direct = cursorOverlay.load() && visible.load();
    napi_value bDirect, bVis, nImgRev, nPosRev;
    napi_get_boolean(env, direct, &bDirect);
    napi_get_boolean(env, cursorState.visible, &bVis);
    napi_create_int64(env, static_cast<int64_t>(cursorState.imageRev), &nImgRev);
    napi_create_int64(env, static_cast<int64_t>(cursorState.posRev), &nPosRev);
    napi_set_named_property(env, out, "direct", bDirect);
    napi_set_named_property(env, out, "visible", bVis);
    napi_set_named_property(env, out, "x", result(env, cursorState.x));
    napi_set_named_property(env, out, "y", result(env, cursorState.y));
    napi_set_named_property(env, out, "w", result(env, static_cast<int>(cursorState.w)));
    napi_set_named_property(env, out, "h", result(env, static_cast<int>(cursorState.h)));
    napi_set_named_property(env, out, "pw", result(env, static_cast<int>(cursorState.pw)));
    napi_set_named_property(env, out, "ph", result(env, static_cast<int>(cursorState.ph)));
    napi_set_named_property(env, out, "imageRev", nImgRev);
    napi_set_named_property(env, out, "posRev", nPosRev);
    napi_set_named_property(env, out, "imgW", result(env, static_cast<int>(cursorState.imgW)));
    napi_set_named_property(env, out, "imgH", result(env, static_cast<int>(cursorState.imgH)));
    if (direct && cursorState.imageRev != 0 &&
        static_cast<int64_t>(cursorState.imageRev) != lastImg &&
        !cursorState.pixels.empty()) {
        void *buf = nullptr;
        napi_value ab = nullptr;
        if (napi_create_arraybuffer(env, cursorState.pixels.size(), &buf, &ab) == napi_ok && buf) {
            memcpy(buf, cursorState.pixels.data(), cursorState.pixels.size());
            napi_set_named_property(env, out, "pixels", ab);
        }
    }
    return out;
}

} // namespace honguo::panel
