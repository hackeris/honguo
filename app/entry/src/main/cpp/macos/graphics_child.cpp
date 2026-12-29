// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.h"

#include <IPCKit/ipc_cparcel.h>
#include <IPCKit/ipc_cremote_object.h>
#include <IPCKit/ipc_cskeleton.h>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <sys/socket.h>
#include <unistd.h>

int honguo_graphics_probe(honguo::Report &report);

namespace {
std::mutex guard;
std::condition_variable connected;
int control = -1;

int connectControl(uint32_t code, const OHIPCParcel *request, OHIPCParcel *, void *)
{
    if (OH_IPCSkeleton_GetCallingUid() != getuid()) return 1909001;
    std::lock_guard lock(guard);
    int fd = -1;
    if (code != 1 || control != -1 || OH_IPCParcel_ReadFileDescriptor(request, &fd) || fd < 0) return 1909002;
    control = fd;
    connected.notify_one();
    return 0;
}
} // namespace

extern "C" __attribute__((visibility("default"))) OHIPCRemoteStub *NativeChildProcess_OnConnect()
{
    return OH_IPCRemoteStub_Create("app.hackeris.honguo.graphics", connectControl, nullptr, nullptr);
}

extern "C" __attribute__((visibility("default"))) void NativeChildProcess_MainProc()
{
    std::unique_lock lock(guard);
    if (!connected.wait_for(lock, std::chrono::seconds(15), [] { return control >= 0; })) return;
    const int fd = control;
    lock.unlock();
    honguo::Report report;
    report.pid = getpid();
    report.exitCode = honguo_graphics_probe(report);
    report.error = report.exitCode ? EIO : 0;
    report.stage = report.error ? honguo::Stage::Failed : honguo::Stage::Exited;
    send(fd, &report, sizeof report, MSG_NOSIGNAL);
    close(fd);
}
