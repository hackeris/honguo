#include "session.h"
#include "panel.h"
#include "ohos/gpu_control.h"

#include <AbilityKit/native_child_process.h>
#include <napi/native_api.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <optional>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef HONGUO_TEST_ROOT
#include <hilog/log.h>
#include <csignal>
#include "stack_target.h"
#endif

namespace honguo {
napi_value manageDownloads(napi_env env, napi_callback_info info);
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
gpu::Control panelStateSent = gpu::Control::None;
bool directCandidate = false;
bool directPresenting = false;
uint64_t directSurface = 0;
std::string desktopDir;
gpu::DisplayRecovery graphicsRecovery;
struct GraphicsLoss {
    int error;
    Clock::time_point settle;
    bool stopping = false;
};
std::optional<GraphicsLoss> graphicsLoss;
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
    graphicsLoss.reset();
    if (control >= 0) close(control);
    if (graphics >= 0) close(graphics);
#ifdef HONGUO_VGPU
    if (directCandidate) stopGraphicsWindow();
#endif
    directCandidate = directPresenting = false;
    panel::setCursorOverlay(false);
    graphics = -1;
    graphicsPid = -1;
    panelStateSent = gpu::Control::None;
    control = -1;
    child = -1;
    if (error) {
        latest.stage = Stage::Failed;
        latest.error = error;
    }
}

bool requestStop()
{
    if (send(control, "S", 1, MSG_NOSIGNAL | MSG_DONTWAIT) != 1) return false;
    deadline = Clock::now() + std::chrono::seconds(5);
    latest.stage = Stage::Stopping;
    return true;
}

void syncGraphicsVisibility()
{
#ifdef HONGUO_VGPU
    if (directCandidate) setGraphicsWindow(panel::isVisible() ? directSurface : 0);
#endif
    if (graphics < 0 || activeMode != Mode::Desktop) return;
    const auto state = panel::isVisible() ? gpu::Control::PanelVisible : gpu::Control::PanelHidden;
    // Retry on the next status update if the socket was backlogged.
    if (state != panelStateSent && gpu::request(graphics, state)) panelStateSent = state;
}

void update(bool checkGraphics = true)
{
    syncGraphicsVisibility();
    while (control >= 0) {
        Report next;
        ssize_t size = recv(control, &next, sizeof next, MSG_TRUNC | MSG_DONTWAIT);
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (checkGraphics && graphics >= 0 && latest.stage != Stage::Stopping && !graphicsLoss) {
                const auto end = gpu::readCompletion(graphics, next);
                if (end == gpu::Completion::Reported && next.pid == graphicsPid &&
                    next.stage == Stage::Running && !next.phase[sizeof next.phase - 1] &&
                    (!strcmp(next.phase, "gpu-frame") || !strcmp(next.phase, "gpu-fallback"))) {
                    directPresenting = !strcmp(next.phase, "gpu-frame");
                } else if (end != gpu::Completion::Pending) {
                    const bool reported = end == gpu::Completion::Reported && next.pid == graphicsPid &&
                        (next.stage == Stage::Failed || next.stage == Stage::Exited);
                    snprintf(latest.phase, sizeof latest.phase, "%s", reported ? "gpu-return" : "gpu-exit");
                    const int error = reported ? (next.error > 0 ? next.error : EPIPE) :
                        (end == gpu::Completion::Closed ? EPIPE : EPROTO);
                    if (activeMode == Mode::Desktop && latest.stage == Stage::Running &&
                        (reported || end == gpu::Completion::Closed)) {
                        // Give a simultaneous launchd exit time to report
                        // its own status, as iDroid's watchDisplay does.
                        graphicsLoss = GraphicsLoss{error, Clock::now() + std::chrono::milliseconds(300)};
                    } else {
                        disconnect(error);
                    }
                    return;
                }
            }
            if (graphicsLoss && !graphicsLoss->stopping && Clock::now() >= graphicsLoss->settle) {
                if (!graphicsRecovery.restart(Clock::now()) || !requestStop()) {
                    disconnect(graphicsLoss->error);
                    return;
                }
                graphicsLoss->stopping = true;
                snprintf(latest.phase, sizeof latest.phase, "gpu-restarting");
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
        if (graphicsLoss && graphicsLoss->stopping &&
            next.stage == Stage::Failed && next.error == ECANCELED) {
            // The supervisor has reaped launchd and cleaned the old group.
            // Reuse the installed system and the running session's options.
            Request request = pendingDesktop;
            if (latest.memory.revision > 0) request.limits = latest.memory.limits;
#ifdef HONGUO_TEST_ROOT
            OH_LOG_Print(LOG_APP, LOG_INFO, 0, "HonguoChild",
                "restarting desktop session=%{public}d graphics=%{public}d errno=%{public}d",
                generation, graphicsPid, graphicsLoss->error);
#endif
            disconnect(0);
            latest = {};
            snprintf(latest.phase, sizeof latest.phase, "gpu-restarting");
            if (int error = launch(desktopDir, request)) disconnect(error);
            return;
        }
        if (!pendingDir.empty() && !next.error &&
            next.stage == (pendingGpu ? Stage::Running : Stage::Exited)) {
            // An installer exits after flushing jobs. The GPU instead keeps
            // the channel open for the whole lifetime of its desktop.
            std::string dir = pendingDir;
            if (pendingGpu) {
                graphics = control;
                graphicsPid = next.pid;
                syncGraphicsVisibility();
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
#if defined(HONGUO_VGPU) && defined(HONGUO_TEST_ROOT)
        struct stat marker{};
        directCandidate = request.mode == Mode::Desktop &&
            stat((dir + "/direct_present").c_str(), &marker) == 0 && S_ISREG(marker.st_mode);
        if (directCandidate) {
            if (FILE *selection = fopen((dir + "/direct_present").c_str(), "r")) {
                directCandidate = fgetc(selection) != '0';
                fclose(selection);
            } else {
                directCandidate = false;
            }
        }
        panel::setCursorOverlay(directCandidate);
        if (directCandidate) {
            config.directWidth = static_cast<uint16_t>(request.width);
            config.directHeight = static_cast<uint16_t>(request.height);
        }
#endif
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
        return startGraphics(sockets[1], config.directWidth, config.directHeight);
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
    if (request.mode == Mode::Desktop && prepared) panel::start(dir + "/macos");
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
    desktopDir = request.mode == Mode::Desktop ? dir : std::string{};
    generation = generation == INT32_MAX ? 1 : generation + 1;
    const int error = launch(dir, request, image);
    if (error) disconnect(error);
    return error ? -error : generation;
}

#ifdef HONGUO_TEST_ROOT
bool readLimits(napi_env env, napi_value obj, MemoryLimits &limits, bool allowEmpty = false)
{
    napi_valuetype type;
    if (napi_typeof(env, obj, &type) != napi_ok || type != napi_object) return false;
    bool changed = false;
    const auto field = [&](const char *name, uint32_t &dest) {
        napi_value value;
        if (napi_get_named_property(env, obj, name, &value) != napi_ok ||
            napi_typeof(env, value, &type) != napi_ok) return false;
        if (type == napi_undefined) return true;
        double x;
        if (type != napi_number || napi_get_value_double(env, value, &x) != napi_ok ||
            !(x >= 0 && x <= INT32_MAX) || x != static_cast<uint32_t>(x)) return false;
        dest = static_cast<uint32_t>(x);
        changed = true;
        return true;
    };
    return field("minFreeMiB", limits.minFreeMiB) && field("minAvailableMiB", limits.minAvailableMiB) &&
        field("maxPageTablesMiB", limits.maxPageTablesMiB) &&
        field("maxPageTableGrowthMiB", limits.maxPageTableGrowthMiB) && (changed || allowEmpty) && limits.valid();
}

bool desktopOptions(napi_env env, napi_value object, Request &request)
{
    napi_value trace;
    napi_valuetype type;
    if (napi_get_named_property(env, object, "traceGuest", &trace) != napi_ok ||
        napi_typeof(env, trace, &type) != napi_ok) return false;
    if (type != napi_undefined) {
        size_t size = 0;
        if (napi_get_value_string_utf8(env, trace, nullptr, 0, &size) != napi_ok || !size ||
            size >= sizeof request.traceGuest || napi_get_value_string_utf8(env, trace, request.traceGuest,
                sizeof request.traceGuest, &size) != napi_ok ||
            strspn(request.traceGuest, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-,") != size)
            return false;
    }
    napi_value timing;
    if (napi_get_named_property(env, object, "timeIpcOnly", &timing) != napi_ok ||
        napi_typeof(env, timing, &type) != napi_ok) return false;
    if (type != napi_undefined) {
        bool only = false;
        if (napi_get_value_bool(env, timing, &only) != napi_ok || (only && !request.traceGuest[0])) return false;
        request.timeIpcOnly = only ? 1 : 0;
    }
    napi_value lean;
    if (napi_get_named_property(env, object, "leanServices", &lean) != napi_ok ||
        napi_typeof(env, lean, &type) != napi_ok) return false;
    if (type != napi_undefined) {
        bool enabled = false;
        if (napi_get_value_bool(env, lean, &enabled) != napi_ok) return false;
        request.leanServices = enabled ? 1 : 0;
    }
    return readLimits(env, object, request.limits, type != napi_undefined || request.traceGuest[0] != 0);
}

// iDroid's kDumpSignal requests guest thread backtraces on its own log.
// Accept only the current launchd or one of its live, same-UID descendants
// which has already installed that handler. Never accept a signal number.
napi_value guestStacks(napi_env env, napi_callback_info info)
{
    napi_value value;
    size_t argc = 1;
    double pid;
    if (napi_get_cb_info(env, info, &argc, &value, nullptr, nullptr) != napi_ok || argc != 1 ||
        napi_get_value_double(env, value, &pid) != napi_ok || !(pid > 1 && pid <= INT32_MAX) ||
        static_cast<int>(pid) != pid) return number(env, -EINVAL);
    std::lock_guard guard(lock);
    update();
    if (control < 0 || activeMode != Mode::Desktop || !pendingDir.empty() ||
        latest.stage != Stage::Running || latest.pid <= 1) return number(env, -ENOENT);
    const auto target = static_cast<pid_t>(pid);
    if (int e = stack_target::check(target, latest.pid, getuid(), stack_target::readStatus))
        return number(env, -e);
    if (kill(target, SIGPWR)) return number(env, -errno);
#ifdef HONGUO_VGPU
    // The stack request has succeeded. The matching host counters are best
    // effort and must neither block this callback nor change its result.
    if (graphics >= 0) (void)gpu::request(graphics, gpu::Control::Counters);
#endif
    return number(env, 0);
}

napi_value setLimits(napi_env env, napi_callback_info info)
{
    napi_value values[2];
    size_t argc = 2;
    if (napi_get_cb_info(env, info, &argc, values, nullptr, nullptr) != napi_ok || argc != 1)
        return number(env, -EINVAL);
    std::lock_guard guard(lock);
    update();
    if (control < 0 || activeMode != Mode::Desktop || !pendingDir.empty() || latest.stage != Stage::Running)
        return number(env, -ENOENT);
    LimitsUpdate change = latest.memory;
    if (!readLimits(env, values[0], change.limits)) return number(env, -EINVAL);
    change.revision = change.revision == INT32_MAX ? 1 : change.revision + 1;
    if (send(control, &change, sizeof change, MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof change)
        return number(env, errno ? -errno : -EIO);
    return number(env, change.revision);
}
#endif

napi_value start(napi_env env, napi_callback_info info)
{
    napi_value values[7];
    size_t argc = 7;
    std::string dir;
    int32_t mode;
    Request request{};
    if (napi_get_cb_info(env, info, &argc, values, nullptr, nullptr) != napi_ok || (argc != 5 && argc != 6) ||
        !readDir(env, values[0], dir) ||
        napi_get_value_int32(env, values[1], &mode) != napi_ok ||
        !isSessionMode(static_cast<Mode>(mode)) ||
        napi_get_value_uint32(env, values[2], &request.width) != napi_ok ||
        napi_get_value_uint32(env, values[3], &request.height) != napi_ok ||
        napi_get_value_uint32(env, values[4], &request.ppi) != napi_ok) return number(env, -EINVAL);
    request.mode = static_cast<Mode>(mode);
    if (argc == 6) {
#ifdef HONGUO_TEST_ROOT
        if (request.mode != Mode::Desktop || !desktopOptions(env, values[5], request))
            return number(env, -EINVAL);
#else
        return number(env, -ENOTSUP);
#endif
    }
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
    graphicsLoss.reset();
    update(false);
    if (control >= 0 && latest.stage != Stage::Stopping) {
        if (pendingGpu || activeMode == Mode::Graphics) {
            disconnect(ECANCELED);
        } else if (activeMode == Mode::Install || !pendingDir.empty()) {
            int rc = OH_Ability_KillChildProcess(child);
            if (rc) return number(env, -rc);
            disconnect(ECANCELED);
        } else if (!requestStop()) disconnect(EPIPE);
    }
    return number(env, generation);
}

napi_value foreground(napi_env env, napi_callback_info info)
{
    napi_value value;
    size_t count = 1;
    bool shown;
    if (napi_get_cb_info(env, info, &count, &value, nullptr, nullptr) != napi_ok || count != 1 ||
        napi_get_value_bool(env, value, &shown) != napi_ok) return number(env, -EINVAL);
    std::lock_guard guard(lock);
    panel::foreground(shown);
    if (!shown) directPresenting = false;
    syncGraphicsVisibility();
    return number(env, 0);
}

napi_value gpuSurface(napi_env env, napi_callback_info info)
{
    auto id = panel::readSurface(env, info);
    if (!id) return number(env, -EINVAL);
    std::lock_guard guard(lock);
    if (id->attached) directSurface = id->id;
    else if (directSurface == id->id) {
        directSurface = 0;
        directPresenting = false;
    }
    syncGraphicsVisibility();
    return number(env, 0);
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
#ifdef HONGUO_TEST_ROOT
    const auto &limits = latest.memory.limits;
    napi_set_named_property(env, out, "limitRevision", number(env, latest.memory.revision));
    napi_set_named_property(env, out, "minFreeMiB", number(env, limits.minFreeMiB));
    napi_set_named_property(env, out, "minAvailableMiB", number(env, limits.minAvailableMiB));
    napi_set_named_property(env, out, "maxPageTablesMiB", number(env, limits.maxPageTablesMiB));
    napi_set_named_property(env, out, "maxPageTableGrowthMiB", number(env, limits.maxPageTableGrowthMiB));
#endif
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
    napi_value direct;
    napi_get_boolean(env, directCandidate, &direct);
    napi_set_named_property(env, out, "directCandidate", direct);
    napi_get_boolean(env, directPresenting && panel::isVisible(), &direct);
    napi_set_named_property(env, out, "directPresenting", direct);
    panel::status(env, out, directCandidate ? pendingDesktop.width : 0, directCandidate ? pendingDesktop.height : 0);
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
        {"foreground", nullptr, foreground, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"surface", nullptr, panel::surface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"gpuSurface", nullptr, gpuSurface, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"cursor", nullptr, panel::cursor, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"input", nullptr, panel::event, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"menuHeight", nullptr, panel::menuHeight, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"clipboard", nullptr, panel::clipboard, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"beginUnicode", nullptr, panel::beginUnicode, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"unicodeState", nullptr, panel::unicodeState, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"downloads", nullptr, manageDownloads, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"install", nullptr, install, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"installed", nullptr, installed, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"start", nullptr, start, nullptr, nullptr, nullptr, napi_default, nullptr},
#ifdef HONGUO_TEST_ROOT
        {"guestStacks", nullptr, guestStacks, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setLimits", nullptr, setLimits, nullptr, nullptr, nullptr, napi_default, nullptr},
#endif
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
