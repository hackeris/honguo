// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.h"
#include "aqua.h"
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
std::mutex channel;
int socketFd = -1;
HeldKeys held;
uint64_t lastSample = 0;
std::string aquaPath;

struct Worker {
    // Owned for the entire thread lifetime. Guard allocation, destruction
    // and notifications from the surface callback with channel.
    std::optional<PanelWake> wake;
    std::thread thread;
    ~Worker() { stop(); }
};
Worker worker;

void receive(int fd, const PanelWake &wake)
{
    Decoder decoder;
    Window window;
    unsigned seen = 0;
#ifdef HONGUO_TEST_ROOT
    uint32_t checked = 0;
#endif
    while (running.load()) {
        const unsigned now = revision.load();
        if (seen != now) {
            seen = now;
            window.release();
            decoder.dirty = true;
        }
        const uint64_t id = surfaceId.load();
        if (id && decoder.dirty && decoder.frames) {
            int rc = window.present(id, decoder);
            lastError.store(rc);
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
        if (!running.load() || event == PanelWake::Event::Closed) break;
        if (event != PanelWake::Event::Input) continue;
        const int rc = readPanel(fd, decoder);
        if (rc) {
            if (rc != -EPIPE) lastError.store(rc);
            break;
        }
    }
}

void listenPanel(std::string path, const PanelWake &wake)
{
    while (running.load()) {
        int fd = connectPanel(path);
        if (fd >= 0) {
            {
                std::lock_guard guard(channel);
                socketFd = fd;
                held.reset();
                lastSample = 0;
                ++connection;
                panelSize.store(0);
                presented.store(0);
                firstVariedFrame.store(0);
                lastError.store(0);
            }
            receive(fd, wake);
            std::lock_guard guard(channel);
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
}

void stop()
{
    running.store(false);
    if (!worker.thread.joinable()) return;
    worker.wake->notify();
    worker.thread.join();
    std::lock_guard guard(channel);
    worker.wake.reset();
}

void status(napi_env env, napi_value target)
{
    std::lock_guard guard(channel);
    napi_value connected, frames, varied;
    napi_get_boolean(env, socketFd >= 0, &connected);
    napi_create_uint32(env, presented.load(), &frames);
    napi_create_uint32(env, firstVariedFrame.load(), &varied);
    napi_set_named_property(env, target, "connected", connected);
    napi_set_named_property(env, target, "frames", frames);
    const auto dimensions = panelSize.load();
    napi_set_named_property(env, target, "panelWidth", result(env, dimensions >> 16));
    napi_set_named_property(env, target, "panelHeight", result(env, dimensions & 65535));
    napi_set_named_property(env, target, "panelConnection", result(env, static_cast<int32_t>(connection)));
    napi_set_named_property(env, target, "firstVariedFrame", varied);
    napi_set_named_property(env, target, "displayError", result(env, lastError.load()));
}

napi_value surface(napi_env env, napi_callback_info info)
{
    napi_value values[2];
    size_t count = 2, length;
    char text[24];
    bool attached;
    if (napi_get_cb_info(env, info, &count, values, nullptr, nullptr) != napi_ok || count != 2 ||
        napi_get_value_string_utf8(env, values[0], text, sizeof text, &length) != napi_ok ||
        !length || length >= sizeof text - 1 ||
        napi_get_value_bool(env, values[1], &attached) != napi_ok) return result(env, -EINVAL);
    uint64_t id = 0;
    const auto parsed = std::from_chars(text, text + length, id);
    if (parsed.ec != std::errc{} || parsed.ptr != text + length || !id) return result(env, -EINVAL);
    if (attached) surfaceId.store(id);
    else if (!surfaceId.compare_exchange_strong(id, 0)) return result(env, 0);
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
        (kind != Stroke && !input(packet, kind, a, b, x, y))) return result(env, -EINVAL);
    std::lock_guard guard(channel);
    if (socketFd < 0) return result(env, -ENOTCONN);
    if (count >= 7 && expected != connection) return result(env, -ESTALE);
    KeyStroke stroke;
    if (kind == Stroke && !stroke.build(a, b, held)) return result(env, -EINVAL);
    const Packet *events = kind == Stroke ? stroke.events.data() : &packet;
    if (!sendInput(socketFd, events, kind == Stroke ? stroke.count : 1, ns, lastSample)) {
        // Reconnect on back pressure. The server releases the old contacts,
        // buttons and modifiers instead of losing only a key-up.
        shutdown(socketFd, SHUT_RDWR);
        return result(env, -EPIPE);
    }
    if (kind == Keyboard) held[a] = b != 0;
    return result(env, 0);
}

napi_value menuHeight(napi_env env, napi_callback_info info)
{
    struct Query {
        napi_async_work work{};
        napi_deferred deferred{};
        uint32_t expected = 0;
        int height = -1;
    };
    auto query = std::make_unique<Query>();
    napi_value arg, promise, label;
    size_t count = 1;
    if (napi_get_cb_info(env, info, &count, &arg, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_uint32(env, arg, &query->expected) != napi_ok ||
        napi_create_string_utf8(env, "HonguoMenu", NAPI_AUTO_LENGTH, &label) != napi_ok ||
        napi_create_promise(env, &query->deferred, &promise) != napi_ok) return nullptr;
    auto execute = [](napi_env, void *data) {
        auto &q = *static_cast<Query *>(data);
        std::string path;
        {
            std::lock_guard guard(channel);
            if (socketFd < 0 || connection != q.expected) return;
            path = aquaPath;
        }
        q.height = Aqua(path, 250).menuHeight();
    };
    auto complete = [](napi_env env, napi_status status, void *data) {
        std::unique_ptr<Query> q(static_cast<Query *>(data));
        if (q->work) napi_delete_async_work(env, q->work);
        napi_resolve_deferred(env, q->deferred, result(env, status == napi_ok ? q->height : -1));
    };
    if (napi_create_async_work(env, nullptr, label, execute, complete, query.get(), &query->work) != napi_ok ||
        napi_queue_async_work(env, query->work) != napi_ok) {
        complete(env, napi_generic_failure, query.release());
    } else {
        query.release();
    }
    return promise;
}

} // namespace honguo::panel
