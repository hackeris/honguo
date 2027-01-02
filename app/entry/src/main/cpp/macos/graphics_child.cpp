// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.h"

#include <IPCKit/ipc_cparcel.h>
#include <IPCKit/ipc_cremote_object.h>
#include <IPCKit/ipc_cskeleton.h>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#ifdef HONGUO_VGPU
#include <atomic>
#include <cstdlib>
#include <native_buffer/buffer_common.h>
#include <native_window/external_window.h>
#include <reims_vgpu.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#ifdef HONGUO_TEST_ROOT
#include <hilog/log.h>
#include "debug_trace.h"
#endif
int honguo_gpu_run(const char *path, void (*ready)(), int owner, void (*presenting)(bool),
    uint16_t width, uint16_t height);
extern "C" void honguo_set_window(void *, uint32_t, uint32_t);
#endif

int honguo_graphics_probe(honguo::Report &report);

namespace {
std::mutex guard;
std::condition_variable connected;
int control = -1;
honguo::Report report;

#ifdef HONGUO_VGPU
std::atomic<bool> running{false};
bool probe = false;

void presenting(bool direct)
{
    honguo::Report event{honguo::Stage::Running};
    event.pid = getpid();
    snprintf(event.phase, sizeof event.phase, "%s", direct ? "gpu-frame" : "gpu-fallback");
    (void)send(control, &event, sizeof event, MSG_DONTWAIT | MSG_NOSIGNAL);
}

void ready()
{
    running.store(true);
    report.stage = probe ? honguo::Stage::Exited : honguo::Stage::Running;
    report.exitCode = probe ? 0 : -1;
    snprintf(report.phase, sizeof report.phase, "gpu-ready");
    send(control, &report, sizeof report, MSG_NOSIGNAL);
}

void watchOwner()
{
    // The host's listener handles control packets. Hangup is always reported,
    // even if the listener or the driver is busy when the owner goes away.
    pollfd pfd{control, 0, 0};
    int result;
    do {
        result = poll(&pfd, 1, -1);
    } while (result < 0 && errno == EINTR);
#ifdef HONGUO_TEST_ROOT
    OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoGraphics",
        "owner channel ended pid=%{public}d events=%{public}x errno=%{public}d",
        getpid(), static_cast<unsigned>(pfd.revents), result < 0 ? errno : 0);
#endif
    if (running.load()) rvg_quiesce_for_exit(2500);
    // gpu-host has detached driver workers. Keep the runtime mapped until
    // the dedicated NCP exits, even if the owner died during initialization.
    _exit(0);
}

int runHost(const honguo::GraphicsRequest &request)
{
    const std::string dir(request.dir);
    const std::string home = dir + "/gpu";
    for (const auto &path : {home, home + "/.cache", home + "/tmp"}) {
        if (mkdir(path.c_str(), 0700) && errno != EEXIST) return errno;
        struct stat st{};
        if (lstat(path.c_str(), &st) || !S_ISDIR(st.st_mode)) return ENOTDIR;
    }
    if (chdir(home.c_str()) || setenv("HOME", home.c_str(), 1) ||
        setenv("XDG_CACHE_HOME", (home + "/.cache").c_str(), 1) ||
        setenv("TMPDIR", (home + "/tmp").c_str(), 1)) return errno;
#ifdef HONGUO_TEST_ROOT
    const auto enabled = [&](const char *name) {
        const std::string path = dir + "/" + name;
        struct stat marker{};
        if (stat(path.c_str(), &marker) || !S_ISREG(marker.st_mode)) return false;
        FILE *selection = fopen(path.c_str(), "r");
        if (!selection) return false;
        const bool on = fgetc(selection) != '0';
        fclose(selection);
        return on;
    };
    if (enabled("gpu_copy_only") && setenv("M2V_NO_OHOS_NB", "1", 1)) return errno;
    if (enabled("gpu_frame_trace") && setenv("HONGUO_GPU_FRAME_TRACE", "1", 1)) return errno;
    if (request.directWidth && enabled("direct_mailbox") && setenv("HONGUO_WSI_MAILBOX", "1", 1))
        return errno;
    // The runtime samples these allocations already. Capture live and idle bytes in the debug log.
    (void)setenv("REIMS_VGPU_LOG", "info,reims_vgpu::rt_gauges=debug", 0);
    int fds[2];
    if (!pipe2(fds, O_CLOEXEC)) {
        if (dup2(fds[1], STDERR_FILENO) >= 0) {
            std::thread([fd = fds[0], dir] {
                honguo::DebugTrace log;
                log.beginTrace(dir + "/honguo-gpu.log");
                char data[4096];
                for (;;) {
                    const ssize_t n = read(fd, data, sizeof data);
                    if (n < 0 && errno == EINTR) continue;
                    if (n <= 0) break;
                    log.record(data, n);
                }
                close(fd);
            }).detach();
        } else close(fds[0]);
        close(fds[1]);
    }
#endif
    probe = request.mode == honguo::Mode::Graphics;
    std::thread(watchOwner).detach();
    const auto path = probe ? home + "/probe.sock" : dir + "/macos/gpu.sock";
    snprintf(report.phase, sizeof report.phase, "gpu-start");
    return honguo_gpu_run(path.c_str(), ready, control, presenting,
        request.directWidth, request.directHeight) ? ENODEV : EPIPE;
}
#endif

int connectControl(uint32_t code, const OHIPCParcel *request, OHIPCParcel *, void *)
{
    if (OH_IPCSkeleton_GetCallingUid() != getuid()) return 1909001;
    std::lock_guard lock(guard);
#ifdef HONGUO_VGPU
    if (code == honguo::kGraphicsDetachWindow) {
        honguo_set_window(nullptr, 0, 0);
        return 0;
    }
    if (code == honguo::kGraphicsAttachWindow) {
        uint32_t width = 0, height = 0;
        if (OH_IPCParcel_ReadUint32(request, &width) || OH_IPCParcel_ReadUint32(request, &height) ||
            !width || !height || width > 4096 || height > 4096) return 1909003;
        OHNativeWindow *window = nullptr;
        if (OH_NativeWindow_ReadFromParcel(const_cast<OHIPCParcel *>(request), &window) || !window) return 1909003;
        if (OH_NativeWindow_NativeWindowHandleOpt(window, SET_BUFFER_GEOMETRY, int(width), int(height)) ||
            OH_NativeWindow_NativeWindowHandleOpt(window, SET_TRANSFORM, NATIVEBUFFER_ROTATE_NONE)) {
            OH_NativeWindow_DestroyNativeWindow(window);
            return 1909003;
        }
#ifdef HONGUO_TEST_ROOT
        OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoGraphics",
            "graphics window attached %{public}ux%{public}u", width, height);
#endif
        honguo_set_window(window, width, height);
        return 0;
    }
#endif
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
    honguo::GraphicsRequest request{};
    pollfd input{fd, POLLIN, 0};
    if (poll(&input, 1, 10000) <= 0 ||
        recv(fd, &request, sizeof request, MSG_DONTWAIT | MSG_TRUNC) != sizeof request ||
        request.dir[0] != '/' || request.dir[sizeof request.dir - 1] ||
        (request.mode != honguo::Mode::Graphics && !honguo::needsGraphics(request.mode))) {
        close(fd);
        return;
    }
    report.pid = getpid();
    report.exitCode = honguo_graphics_probe(report);
    report.error = report.exitCode ? EIO : 0;
#ifdef HONGUO_VGPU
    if (!report.error) {
        report.error = runHost(request);
        report.exitCode = 1;
    }
#endif
    report.stage = report.error ? honguo::Stage::Failed : honguo::Stage::Exited;
#ifdef HONGUO_TEST_ROOT
    OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoGraphics",
        "worker returned pid=%{public}d phase=%{public}s errno=%{public}d",
        report.pid, report.phase, report.error);
#endif
    send(fd, &report, sizeof report, MSG_NOSIGNAL);
    close(fd);
#ifdef HONGUO_VGPU
    _exit(1);
#endif
}
