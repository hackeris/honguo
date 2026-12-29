// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel.h"
#include "panel_window.h"
#include <atomic>
#include <charconv>
#include <chrono>
#include <mutex>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>

namespace honguo::panel {
namespace {

std::atomic<uint64_t> surfaceId{0};
std::atomic<unsigned> revision{0};
std::atomic<int> lastError{0};
std::atomic<uint32_t> presented{0};
std::atomic<bool> running{false};
std::mutex channel;
int socketFd = -1;

int connectPanel(const std::string &path)
{
    sockaddr_un address{};
    if (path.empty() || path.size() >= sizeof address.sun_path) return -ENAMETOOLONG;
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -errno;
    int error = 0;
    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof address)) error = errno;
    ucred peer{};
    socklen_t size = sizeof peer;
    if (!error && (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) ||
                   size != sizeof peer || peer.uid != geteuid())) error = EPERM;
    const Packet cursor{tag("IDCU"), 1, 0, 0, 0};
    if (!error && send(fd, cursor.data(), sizeof cursor, MSG_NOSIGNAL) != sizeof cursor) error = EPIPE;
    if (!error) return fd;
    close(fd);
    return -error;
}

void receive(int fd)
{
    Decoder decoder;
    Window window;
    unsigned seen = 0;
    std::vector<uint8_t> buffer(256 * 1024);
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
                presented.store(decoder.frames);
                decoder.dirty = false;
            }
        }
        pollfd wait{fd, POLLIN, 0};
        const int ready = poll(&wait, 1, decoder.dirty && id ? 16 : 48);
        if (!ready || (ready < 0 && errno == EINTR)) continue;
        if (ready < 0 || !(wait.revents & POLLIN)) break;
        const ssize_t count = recv(fd, buffer.data(), buffer.size(), 0);
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (count <= 0) break;
        if (!decoder.feed(buffer.data(), static_cast<size_t>(count))) {
            lastError.store(-EPROTO);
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
                presented.store(0);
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
    lastError.store(0);
    presented.store(0);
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
    napi_value connected, frames;
    napi_get_boolean(env, socketFd >= 0, &connected);
    napi_create_uint32(env, presented.load(), &frames);
    napi_set_named_property(env, target, "connected", connected);
    napi_set_named_property(env, target, "frames", frames);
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
        !input(packet, kind, a, b, x, y)) return result(env, -EINVAL);
    std::lock_guard guard(channel);
    if (socketFd < 0) return result(env, -ENOTCONN);
    if (send(socketFd, packet.data(), sizeof packet, MSG_NOSIGNAL) != sizeof packet) {
        // Reconnect on back pressure. The server releases the old contacts,
        // buttons and modifiers instead of losing only a key-up.
        shutdown(socketFd, SHUT_RDWR);
        return result(env, -EPIPE);
    }
    return result(env, 0);
}

} // namespace honguo::panel
