// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.h"

#include <AbilityKit/native_child_process.h>
#include <IPCKit/ipc_cparcel.h>
#include <IPCKit/ipc_cremote_object.h>
#include <atomic>
#include <cerrno>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace honguo {
namespace {

// The platform callback has no userData argument. Never reuse a pending
// descriptor for a later request, even when the caller has disconnected.
std::atomic<int> pending{-1};

void handoff(int fd, int result, OHIPCRemoteProxy *remote)
{
    if (!result && !remote) result = ENOTCONN;
    if (!result) {
        auto *request = OH_IPCParcel_Create();
        auto *reply = OH_IPCParcel_Create();
        result = request && reply ? OH_IPCParcel_WriteFileDescriptor(request, fd) : ENOMEM;
        if (!result) result = OH_IPCRemoteProxy_SendRequest(remote, 1, request, reply, nullptr);
        if (request) OH_IPCParcel_Destroy(request);
        if (reply) OH_IPCParcel_Destroy(reply);
    }
    if (remote) OH_IPCRemoteProxy_Destroy(remote);
    if (result) {
        Report report{Stage::Failed, result};
        send(fd, &report, sizeof report, MSG_NOSIGNAL);
    }
    close(fd);
}

void created(int result, OHIPCRemoteProxy *remote)
{
    const int fd = pending.exchange(-1);
    if (fd < 0) {
        if (remote) OH_IPCRemoteProxy_Destroy(remote);
        return;
    }
    std::thread(handoff, fd, result, remote).detach();
}

} // namespace

int startGraphics(int fd)
{
    int idle = -1;
    if (!pending.compare_exchange_strong(idle, fd)) {
        close(fd);
        return EBUSY;
    }
    const int result = OH_Ability_CreateNativeChildProcess("libhonguo_graphics.so", created);
    if (result && pending.compare_exchange_strong(fd, -1)) close(fd);
    return result;
}
} // namespace honguo
