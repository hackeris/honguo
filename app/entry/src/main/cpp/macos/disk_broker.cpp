// SPDX-License-Identifier: GPL-3.0-or-later
#include "disk_broker.h"
#include "ohos/disk_wire.h"
#include "session.h"
#include <AbilityKit/native_child_process.h>
#include <functional>

namespace honguo::disk {
namespace {

int listenAt(const std::string &path)
{
    sockaddr_un address{};
    if (path.size() >= sizeof address.sun_path) return -1;
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, path.c_str(), path.size() + 1);
    struct stat old{};
    if (!lstat(path.c_str(), &old)) {
        if (!S_ISSOCK(old.st_mode) || old.st_uid != geteuid() || unlink(path.c_str())) return -1;
    } else if (errno != ENOENT) return -1;

    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listener < 0) return -1;
    if (bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof address)) {
        close(listener);
        return -1;
    }
    if (listen(listener, SOMAXCONN)) {
        unlink(path.c_str());
        close(listener);
        return -1;
    }
    return listener;
}

void handOff(int socket, std::string &home)
{
    ucred sender{};
    if (!peer(socket, sender)) return;
    std::string key(kControl);
    NativeChildProcess_Fd input{key.data(), socket, nullptr};
    NativeChildProcess_Args args{home.data(), {&input}};
    NativeChildProcess_Options options{};
    options.isolationMode = NCP_ISOLATION_MODE_NORMAL;
    int32_t child = -1;
    if (OH_Ability_StartNativeChildProcess("libhonguo_installer.so:RunHonguoDisk", args, options, &child)) {
        Reply reply{EIO, "cannot start disk image worker"};
        send(socket, &reply, sizeof reply, MSG_NOSIGNAL | MSG_DONTWAIT);
    }
}

void serve(int listener, std::string home, const panel::PanelWake &wake, const std::atomic<bool> &active)
{
    using Event = panel::PanelWake::Event;
    while (active.load()) {
        const auto ready = wake.wait(listener);
        if (ready == Event::Closed || !active.load()) break;
        if (ready != Event::Input) continue;
        int socket = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (socket < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == ECONNABORTED) continue;
            break;
        }
        handOff(socket, home);
        close(socket);
    }
    close(listener);
    unlink((home + endpoint).c_str());
}

} // namespace

void Broker::start(const std::string &home)
{
    stop();
    wake.emplace();
    if (!wake->available()) return;
    int listener = listenAt(home + endpoint);
    if (listener < 0) return;
    active.store(true);
    server = std::thread(serve, listener, home, std::cref(*wake), std::cref(active));
}

void Broker::stop()
{
    if (server.joinable()) {
        active.store(false);
        wake->notify();
        server.join();
    }
    wake.reset();
}

} // namespace honguo::disk
