// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.h"

#include <AbilityKit/native_child_process.h>
#include <IPCKit/ipc_cparcel.h>
#include <IPCKit/ipc_cremote_object.h>
#include <cerrno>
#include <condition_variable>
#include <mutex>
#include <native_window/external_window.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#ifdef HONGUO_TEST_ROOT
#include <hilog/log.h>
#endif

namespace honguo {
namespace {

// The platform callback has no userData argument. Never reuse a pending
// descriptor for a later request, even when the caller has disconnected.
std::mutex lock;
std::condition_variable changed;
int pending = -1;
struct Size { uint16_t width; uint16_t height; };
Size pendingSize{};
uint64_t session = 0;
uint64_t surface = 0;

int transfer(OHIPCRemoteProxy *remote, uint64_t id, Size size)
{
    OHNativeWindow *window = nullptr;
    if (id) {
        const int error = OH_NativeWindow_CreateNativeWindowFromSurfaceId(id, &window);
        if (error || !window) return error ? error : ENODEV;
    }
    auto *parcel = OH_IPCParcel_Create();
    auto *reply = OH_IPCParcel_Create();
    int error = parcel && reply ? 0 : ENOMEM;
    if (!error && window) error = OH_IPCParcel_WriteUint32(parcel, size.width);
    if (!error && window) error = OH_IPCParcel_WriteUint32(parcel, size.height);
    if (!error && window) error = OH_NativeWindow_WriteToParcel(window, parcel);
    if (!error) error = OH_IPCRemoteProxy_SendRequest(remote, id ? kGraphicsAttachWindow : kGraphicsDetachWindow,
        parcel, reply, nullptr);
    if (parcel) OH_IPCParcel_Destroy(parcel);
    if (reply) OH_IPCParcel_Destroy(reply);
    if (window) OH_NativeWindow_DestroyNativeWindow(window);
    return error;
}

void offerWindow(OHIPCRemoteProxy *remote, uint64_t launch, Size size)
{
    std::unique_lock guard(lock);
    uint64_t attempted = 0;
    while (launch == session) {
        changed.wait(guard, [&] { return launch != session || attempted != surface; });
        if (launch != session) return;
        attempted = surface;
        guard.unlock();
        const int error = transfer(remote, attempted, size);
#ifdef HONGUO_TEST_ROOT
        if (error) OH_LOG_Print(LOG_APP, LOG_WARN, 0, "HonguoGraphics",
            "graphics window transfer failed attach=%{public}d error=%{public}d", attempted != 0, error);
#else
        (void)error;
#endif
        guard.lock();
    }
}

void handoff(int fd, int result, OHIPCRemoteProxy *remote, uint64_t launch, Size size)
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
    if (result) {
        Report report{Stage::Failed, result};
        send(fd, &report, sizeof report, MSG_NOSIGNAL);
    }
    close(fd);
    if (!result && size.width && size.height) offerWindow(remote, launch, size);
    if (remote) OH_IPCRemoteProxy_Destroy(remote);
}

void created(int result, OHIPCRemoteProxy *remote)
{
    std::lock_guard guard(lock);
    const int fd = pending;
    pending = -1;
    if (fd < 0) {
        if (remote) OH_IPCRemoteProxy_Destroy(remote);
        return;
    }
    std::thread(handoff, fd, result, remote, session, pendingSize).detach();
}

} // namespace

void setGraphicsWindow(uint64_t id)
{
    std::lock_guard guard(lock);
    if (surface != id) {
        surface = id;
        changed.notify_all();
    }
}

void stopGraphicsWindow()
{
    std::lock_guard guard(lock);
    ++session;
    surface = 0;
    // An uncancellable platform callback must still consume the old FD,
    // but it cannot offer a window after that launch has been stopped.
    pendingSize = {};
    changed.notify_all();
}

int startGraphics(int fd, uint16_t directWidth, uint16_t directHeight)
{
    {
        std::lock_guard guard(lock);
        if (pending >= 0) {
            close(fd);
            return EBUSY;
        }
        pending = fd;
        pendingSize = {directWidth, directHeight};
    }
    const int result = OH_Ability_CreateNativeChildProcess("libhonguo_graphics.so", created);
    if (result) {
        std::lock_guard guard(lock);
        if (pending == fd) {
            pending = -1;
            close(fd);
        }
    }
    return result;
}
} // namespace honguo
