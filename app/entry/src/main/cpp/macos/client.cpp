#include "session.h"
#include "panel.h"

#include <AbilityKit/native_child_process.h>
#include <napi/native_api.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#ifdef HONGUO_TEST_ROOT
#include <hilog/log.h>
#endif

namespace honguo {
namespace {

using Clock = std::chrono::steady_clock;
std::mutex lock;
int control = -1;
int32_t child = -1;
int32_t generation = 0;
Report latest{Stage::Exited};
Mode activeMode = Mode::Fixture;
Clock::time_point deadline;
std::string pendingDir;
Request pendingDesktop{};
bool pendingGpu = false;
int graphics = -1;
int32_t graphicsPid = -1;
int launch(std::string dir, Request request, int image = -1, bool prepared = false);

#ifdef HONGUO_TEST_ROOT
void childExit(int32_t pid, int32_t signal)
{
    OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoChild",
        "exit pid=%{public}d signal=%{public}d", pid, signal);
}
#endif

void disconnect(int error)
{
#ifdef HONGUO_TEST_ROOT
    if (error) OH_LOG_Print(LOG_APP, LOG_WARN, 0, "HonguoChild",
        "session=%{public}d worker=%{public}d graphics=%{public}d phase=%{public}s errno=%{public}d",
        generation, child, graphicsPid, latest.phase, error);
#endif
    if (activeMode == Mode::Desktop && pendingDir.empty()) panel::stop();
    pendingGpu = false;
    pendingDir.clear();
    if (control >= 0) close(control);
    if (graphics >= 0) close(graphics);
    graphics = -1;
    graphicsPid = -1;
    control = -1;
    child = -1;
    if (error) {
        latest.stage = Stage::Failed;
        latest.error = error;
    }
}

void update()
{
    while (control >= 0) {
        Report next;
        ssize_t size = recv(control, &next, sizeof next, MSG_TRUNC | MSG_DONTWAIT);
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (graphics >= 0 && latest.stage != Stage::Stopping) {
                char msg;
                if (recv(graphics, &msg, 1, MSG_PEEK | MSG_DONTWAIT) == 0) {
                    snprintf(latest.phase, sizeof latest.phase, "gpu-exit");
                    disconnect(EPIPE);
                    return;
                }
            }
            if ((latest.stage == Stage::Preparing || latest.stage == Stage::Stopping) && Clock::now() >= deadline)
                disconnect(ETIMEDOUT);
            return;
        }
        if (size != sizeof next || next.stage < Stage::Running || next.stage > Stage::Failed ||
            next.output[sizeof next.output - 1] || next.diagnostic[sizeof next.diagnostic - 1] ||
            next.phase[sizeof next.phase - 1]) {
            disconnect(size == 0 ? EPIPE : EPROTO);
            return;
        }
        if (latest.stage == Stage::Stopping && next.stage == Stage::Running) continue;
        if (!pendingDir.empty() && !next.error &&
            next.stage == (pendingGpu ? Stage::Running : Stage::Exited)) {
            // An installer exits after flushing jobs. The GPU instead keeps
            // the channel open for the whole lifetime of its desktop.
            std::string dir = pendingDir;
            if (pendingGpu) {
                graphics = control;
                graphicsPid = next.pid;
                control = -1;
                pendingGpu = false;
                pendingDir.clear();
            } else {
                disconnect(0);
            }
            latest = {};
            if (int error = launch(dir, pendingDesktop, -1, true)) disconnect(error);
            return;
        }
        latest = next;
        if (next.stage == Stage::Exited || next.stage == Stage::Failed) disconnect(0);
    }
}

int launch(std::string dir, Request request, int image, bool prepared)
{
#ifdef HONGUO_IKERNEL
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets)) return errno;
    std::string key(kControl), imageKey(kImage);
    NativeChildProcess_Fd file{imageKey.data(), image, nullptr};
    NativeChildProcess_Fd input{key.data(), sockets[1], image < 0 ? nullptr : &file};
    NativeChildProcess_Args args{dir.data(), {&input}};
    NativeChildProcess_Options options{};
    options.isolationMode = NCP_ISOLATION_MODE_NORMAL;
    control = sockets[0];
    deadline = Clock::now() + std::chrono::seconds(15);
#ifdef HONGUO_VGPU
    pendingGpu = needsGraphics(request.mode) && prepared && graphics < 0;
#endif
#if defined(HONGUO_TEST_ROOT) || defined(HONGUO_VGPU)
    if (pendingGpu || request.mode == Mode::Graphics) {
        if (pendingGpu) pendingDir = dir;
        GraphicsRequest config{request.mode, {}};
        if (dir.size() >= sizeof config.dir) {
            close(sockets[1]);
            return ENAMETOOLONG;
        }
        memcpy(config.dir, dir.c_str(), dir.size() + 1);
        if (send(control, &config, sizeof config, MSG_NOSIGNAL) != sizeof config) {
            const int error = errno;
            close(sockets[1]);
            return error ? error : EIO;
        }
        deadline = Clock::now() + std::chrono::seconds(30);
        return startGraphics(sockets[1]);
    }
#endif
    const bool installing = request.mode == Mode::Install;
    const bool preparing = needsGraphics(request.mode) && !prepared;
    if (preparing) {
        pendingDir = dir;
        pendingDesktop = request;
    }
    const char *entry = installing ? kInstaller : (preparing ? kRefresh : kChild);
    int error = OH_Ability_StartNativeChildProcess(entry, args, options, &child);
    close(sockets[1]);
    if (error) return error;
    if (child <= 0 || child == getpid()) return EPROTO;
    if (!installing && send(control, &request, sizeof request, MSG_NOSIGNAL) != sizeof request)
        return errno ? errno : EIO;
    if (request.mode == Mode::Desktop && prepared) panel::start(dir + "/macos/panel.sock");
    return 0;
#else
    (void)dir;
    (void)request;
    (void)image;
    (void)prepared;
    return ENOSYS;
#endif
}

napi_value number(napi_env env, int32_t value)
{
    napi_value out = nullptr;
    napi_create_int32(env, value, &out);
    return out;
}

bool readDir(napi_env env, napi_value value, std::string &dir)
{
    char buffer[512];
    size_t length;
    if (napi_get_value_string_utf8(env, value, buffer, sizeof buffer, &length) != napi_ok ||
        !length || length >= sizeof buffer - 1 || length != strlen(buffer) || buffer[0] != '/') return false;
    dir.assign(buffer, length);
    return true;
}

int begin(const std::string &dir, Request request, int image = -1)
{
    std::lock_guard guard(lock);
    update();
    if (control >= 0) return -EBUSY;
    latest = {};
    activeMode = request.mode;
    generation = generation == INT32_MAX ? 1 : generation + 1;
    const int error = launch(dir, request, image);
    if (error) disconnect(error);
    return error ? -error : generation;
}

napi_value start(napi_env env, napi_callback_info info)
{
    napi_value values[4];
    size_t argc = 4;
    std::string dir;
    int32_t mode;
    Request request{};
    if (napi_get_cb_info(env, info, &argc, values, nullptr, nullptr) != napi_ok || argc != 4 ||
        !readDir(env, values[0], dir) ||
        napi_get_value_int32(env, values[1], &mode) != napi_ok ||
        !isSessionMode(static_cast<Mode>(mode)) ||
        napi_get_value_uint32(env, values[2], &request.width) != napi_ok ||
        napi_get_value_uint32(env, values[3], &request.height) != napi_ok) return number(env, -EINVAL);
    request.mode = static_cast<Mode>(mode);
    return number(env, begin(dir, request));
}

napi_value install(napi_env env, napi_callback_info info)
{
    napi_value values[2];
    size_t argc = 2;
    std::string dir;
    int32_t image;
    if (napi_get_cb_info(env, info, &argc, values, nullptr, nullptr) != napi_ok || argc != 2 ||
        !readDir(env, values[0], dir) || napi_get_value_int32(env, values[1], &image) != napi_ok ||
        image < 0 || fcntl(image, F_GETFD) < 0) return number(env, -EBADF);
    return number(env, begin(dir, {Mode::Install, 0, 0}, image));
}

napi_value installed(napi_env env, napi_callback_info info)
{
    napi_value value;
    size_t argc = 1;
    std::string dir;
    const bool present = napi_get_cb_info(env, info, &argc, &value, nullptr, nullptr) == napi_ok && argc == 1 &&
        readDir(env, value, dir) && !access((dir + "/macos/honguo.json").c_str(), R_OK) &&
        !access((dir + "/macos/root/usr/lib/dyld").c_str(), R_OK) &&
        !access((dir + "/macos/root/sbin/launchd").c_str(), R_OK);
    return napi_get_boolean(env, present, &value) == napi_ok ? value : nullptr;
}

napi_value stop(napi_env env, napi_callback_info)
{
    std::lock_guard guard(lock);
    update();
    if (control >= 0 && latest.stage != Stage::Stopping) {
        if (pendingGpu || activeMode == Mode::Graphics) {
            disconnect(ECANCELED);
        } else if (activeMode == Mode::Install || !pendingDir.empty()) {
            int rc = OH_Ability_KillChildProcess(child);
            if (rc) return number(env, -rc);
            disconnect(ECANCELED);
        } else if (send(control, "S", 1, MSG_NOSIGNAL | MSG_DONTWAIT) != 1) disconnect(EPIPE);
        else {
            deadline = Clock::now() + std::chrono::seconds(5);
            latest.stage = Stage::Stopping;
        }
    }
    return number(env, generation);
}

napi_value status(napi_env env, napi_callback_info)
{
    std::lock_guard guard(lock);
    update();
    napi_value out;
    if (napi_create_object(env, &out) != napi_ok) return nullptr;
    const auto text = [&](const char *key, const char *value) {
        napi_value string;
        if (napi_create_string_utf8(env, value, NAPI_AUTO_LENGTH, &string) == napi_ok)
            napi_set_named_property(env, out, key, string);
    };
    const char *stages[] = {"preparing", "running", "stopping", "exited", "failed"};
    text("stage", generation ? stages[static_cast<int>(latest.stage)] : "idle");
    text("phase", latest.phase);
    text("output", latest.output);
    text("diagnostic", latest.diagnostic);
    napi_set_named_property(env, out, "generation", number(env, generation));
    napi_set_named_property(env, out, "status", number(env, -latest.error));
    napi_set_named_property(env, out, "exitCode", number(env, latest.exitCode));
    napi_set_named_property(env, out, "signal", number(env, latest.signal));
    napi_set_named_property(env, out, "pid", number(env, latest.pid));
    napi_set_named_property(env, out, "mode", number(env, static_cast<int>(activeMode)));
    napi_value bytes, files, peak;
    napi_create_double(env, static_cast<double>(latest.peakRssKiB), &peak);
    napi_set_named_property(env, out, "peakRssKiB", peak);
    napi_create_double(env, static_cast<double>(latest.bytes), &bytes);
    napi_create_double(env, static_cast<double>(latest.files), &files);
    napi_set_named_property(env, out, "bytes", bytes);
    napi_set_named_property(env, out, "files", files);
    napi_value available;
#ifdef HONGUO_IKERNEL
    napi_get_boolean(env, true, &available);
#else
    napi_get_boolean(env, false, &available);
#endif
    napi_set_named_property(env, out, "available", available);
    panel::status(env, out);
    return out;
}

napi_value init(napi_env env, napi_value exports)
{
#ifdef HONGUO_TEST_ROOT
    const auto error = OH_Ability_RegisterNativeChildProcessExitCallback(childExit);
    if (error != NCP_NO_ERROR)
        OH_LOG_Print(LOG_APP, LOG_WARN, 0, "HonguoChild", "exit callback error=%{public}d", int(error));
#endif
    const napi_property_descriptor props[] = {
        {"surface", nullptr, panel::surface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"input", nullptr, panel::event, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"install", nullptr, install, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"installed", nullptr, installed, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"start", nullptr, start, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"stop", nullptr, stop, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"status", nullptr, status, nullptr, nullptr, nullptr, napi_default, nullptr}
    };
    if (napi_define_properties(env, exports, sizeof props / sizeof *props, props) != napi_ok) return nullptr;
    return exports;
}
} // namespace
} // namespace honguo

static napi_module module = {1, 0, nullptr, honguo::init, "honguo", nullptr, {nullptr}};
extern "C" __attribute__((constructor)) void registerHonguo()
{
    napi_module_register(&module);
}
