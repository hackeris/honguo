// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.h"
#include "panel_window.h"
#include "panel_socket.h"
#include <atomic>
#include <charconv>
#include <chrono>
#include <mutex>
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

void receive(int fd)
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
        pollfd wait{fd, POLLIN, 0};
        const int ready = poll(&wait, 1, decoder.dirty && id ? 16 : 48);
        if (!ready || (ready < 0 && errno == EINTR)) continue;
        if (ready < 0 || !(wait.revents & POLLIN)) break;
        const int rc = readPanel(fd, decoder);
        if (rc) {
            if (rc != -EPIPE) lastError.store(rc);
            break;
        }
    }
}

void listenPanel(std::string path)
{
    while (running.load()) {
        int fd = connectPanel(path);
        if (fd >= 0) {
            {
                std::lock_guard guard(channel);
                socketFd = fd;
                held.reset();
                ++connection;
                panelSize.store(0);
                presented.store(0);
                firstVariedFrame.store(0);
                lastError.store(0);
            }
            receive(fd);
            std::lock_guard guard(channel);
            socketFd = -1;
            close(fd);
        } else if (fd != -ENOENT && fd != -ECONNREFUSED && fd != -EAGAIN) {
            lastError.store(fd);
        }
        for (int i = 0; i < 5 && running.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(32));
    }
}

struct Worker {
    std::thread thread;
    ~Worker() { stop(); }
};
Worker worker;

napi_value result(napi_env env, int code)
{
    napi_value number;
    return napi_create_int32(env, code, &number) == napi_ok ? number : nullptr;
}

} // namespace

void start(const std::string &path)
{
    stop();
    panelSize.store(0);
    lastError.store(0);
    presented.store(0);
    firstVariedFrame.store(0);
    running.store(true);
    worker.thread = std::thread(listenPanel, path);
}

void stop()
{
    running.store(false);
    if (worker.thread.joinable()) worker.thread.join();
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
    return result(env, 0);
}

napi_value event(napi_env env, napi_callback_info info)
{
    napi_value values[5];
    size_t count = 5;
    int32_t kind;
    uint32_t a, b;
    double x, y;
    Packet packet;
    if (napi_get_cb_info(env, info, &count, values, nullptr, nullptr) != napi_ok || count != 5 ||
        napi_get_value_int32(env, values[0], &kind) != napi_ok ||
        napi_get_value_uint32(env, values[1], &a) != napi_ok ||
        napi_get_value_uint32(env, values[2], &b) != napi_ok ||
        napi_get_value_double(env, values[3], &x) != napi_ok ||
        napi_get_value_double(env, values[4], &y) != napi_ok ||
        (kind != Stroke && !input(packet, kind, a, b, x, y))) return result(env, -EINVAL);
    std::lock_guard guard(channel);
    if (socketFd < 0) return result(env, -ENOTCONN);
    KeyStroke stroke;
    if (kind == Stroke && !stroke.build(a, b, held)) return result(env, -EINVAL);
    const Packet *events = kind == Stroke ? stroke.events.data() : &packet;
    const size_t bytes = (kind == Stroke ? stroke.count : 1) * sizeof(Packet);
    if (send(socketFd, events, bytes, MSG_NOSIGNAL) != static_cast<ssize_t>(bytes)) {
        // Reconnect on back pressure. The server releases the old contacts,
        // buttons and modifiers instead of losing only a key-up.
        shutdown(socketFd, SHUT_RDWR);
        return result(env, -EPIPE);
    }
    if (kind == Keyboard) held[a] = b != 0;
    return result(env, 0);
}

} // namespace honguo::panel
