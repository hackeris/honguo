#include "session.h"

#include <AbilityKit/native_child_process.h>
#include <napi/native_api.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace honguo {
namespace {

using Clock = std::chrono::steady_clock;
std::mutex lock;
int control = -1;
int32_t child = -1;
int32_t generation = 0;
Report latest{Stage::Exited};
Clock::time_point deadline;

void disconnect(int error)
{
    if (control >= 0) close(control);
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
            if ((latest.stage == Stage::Preparing || latest.stage == Stage::Stopping) && Clock::now() >= deadline)
                disconnect(ETIMEDOUT);
            return;
        }
        if (size != sizeof next || next.stage < Stage::Running || next.stage > Stage::Failed ||
            next.output[sizeof next.output - 1] || next.diagnostic[sizeof next.diagnostic - 1]) {
            disconnect(size == 0 ? EPIPE : EPROTO);
            return;
        }
        if (latest.stage == Stage::Stopping && next.stage == Stage::Running) continue;
        latest = next;
        if (next.stage == Stage::Exited || next.stage == Stage::Failed) disconnect(0);
    }
}

int launch(std::string dir, Request request)
{
#ifdef HONGUO_IKERNEL
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets)) return errno;
    char key[] = "honguoSession";
    NativeChildProcess_Fd input{key, sockets[1], nullptr};
    NativeChildProcess_Args args{dir.data(), {&input}};
    NativeChildProcess_Options options{};
    options.isolationMode = NCP_ISOLATION_MODE_NORMAL;
    control = sockets[0];
    int error = OH_Ability_StartNativeChildProcess(kChild, args, options, &child);
    close(sockets[1]);
    if (error) return error;
    if (child <= 0 || child == getpid()) return EPROTO;
    if (send(control, &request, sizeof request, MSG_NOSIGNAL) != sizeof request) return errno ? errno : EIO;
    deadline = Clock::now() + std::chrono::seconds(15);
    return 0;
#else
    (void)dir;
    (void)request;
    return ENOSYS;
#endif
}

napi_value number(napi_env env, int32_t value)
{
    napi_value out = nullptr;
    napi_create_int32(env, value, &out);
    return out;
}

napi_value start(napi_env env, napi_callback_info info)
{
    napi_value values[4];
    size_t argc = 4;
    char dir[512];
    size_t length;
    int32_t mode;
    Request request{};
    if (napi_get_cb_info(env, info, &argc, values, nullptr, nullptr) != napi_ok || argc != 4 ||
        napi_get_value_string_utf8(env, values[0], dir, sizeof dir, &length) != napi_ok ||
        length == 0 || length >= sizeof dir - 1 || length != strlen(dir) || dir[0] != '/' ||
        napi_get_value_int32(env, values[1], &mode) != napi_ok ||
        mode < static_cast<int>(Mode::Fixture) || mode > static_cast<int>(Mode::Desktop) ||
        napi_get_value_uint32(env, values[2], &request.width) != napi_ok ||
        napi_get_value_uint32(env, values[3], &request.height) != napi_ok) return number(env, -EINVAL);
    request.mode = static_cast<Mode>(mode);
    std::lock_guard guard(lock);
    update();
    if (control >= 0) return number(env, -EBUSY);
    latest = {};
    ++generation;
    int error = launch(dir, request);
    if (error) disconnect(error);
    return number(env, error ? -error : generation);
}

napi_value stop(napi_env env, napi_callback_info)
{
    std::lock_guard guard(lock);
    update();
    if (control >= 0 && latest.stage != Stage::Stopping) {
        if (send(control, "S", 1, MSG_NOSIGNAL | MSG_DONTWAIT) != 1) disconnect(EPIPE);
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
    text("output", latest.output);
    text("diagnostic", latest.diagnostic);
    napi_set_named_property(env, out, "generation", number(env, generation));
    napi_set_named_property(env, out, "status", number(env, -latest.error));
    napi_set_named_property(env, out, "exitCode", number(env, latest.exitCode));
    napi_set_named_property(env, out, "signal", number(env, latest.signal));
    napi_set_named_property(env, out, "pid", number(env, latest.pid));
    napi_value available;
#ifdef HONGUO_IKERNEL
    napi_get_boolean(env, true, &available);
#else
    napi_get_boolean(env, false, &available);
#endif
    napi_set_named_property(env, out, "available", available);
    return out;
}

napi_value init(napi_env env, napi_value exports)
{
    const napi_property_descriptor props[] = {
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
