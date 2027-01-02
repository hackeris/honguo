#include "session.h"
#include "fixtures/ikernel_root.h"
#include "pressure.h"
#include "ohos/cache_history.h"
#include "ohos/panel_peer.h"
#include "ohos/runtime_probe.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <string>
#include <sys/prctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#ifdef HONGUO_TEST_ROOT
#include "ohos/fetch_stats.h"
#include "ohos/launch_clock.h"
#include "debug_trace.h"
#endif

namespace honguo {
namespace {

#ifdef HONGUO_TEST_ROOT
struct FaultStats {
    honguo::FetchStats *stats = nullptr;
    explicit FaultStats(bool enabled)
    {
        if (!enabled) return;
        void *p = mmap(nullptr, sizeof *stats, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        stats = p == MAP_FAILED ? nullptr : new (p) honguo::FetchStats{};
        honguo::fetchStats = stats;
    }
    void describe(Report &report)
    {
        if (!stats) return;
        char tail[sizeof report.diagnostic];
        snprintf(tail, sizeof tail, "faults=%u live=%u stage=%u pc=%llx addr=%llx code=%d ",
            stats->faults.load(), stats->live.load(), stats->stage.load(),
            static_cast<unsigned long long>(stats->pc.load()), static_cast<unsigned long long>(stats->target.load()),
            stats->code.load());
        const auto n = strlen(tail);
        const auto old = strlen(report.diagnostic);
        const auto keep = std::min(old, sizeof tail - n - 1);
        memcpy(tail + n, report.diagnostic + old - keep, keep);
        memcpy(report.diagnostic, tail, n + keep);
        report.diagnostic[n + keep] = 0;
    }
    ~FaultStats()
    {
        honguo::fetchStats = nullptr;
        if (stats) munmap(stats, sizeof *stats);
    }
};
#endif

struct Scratch {
    std::string path;
    std::string guestProbe;
    ~Scratch()
    {
        if (!guestProbe.empty()) unlink(guestProbe.c_str());
        if (!path.empty()) {
            nftw(path.c_str(), [](const char *p, const struct stat *, int, struct FTW *) {
                return remove(p);
            }, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
        }
    }
};

#if defined(HONGUO_TEST_ROOT) && defined(HONGUO_VGPU)
extern "C" const unsigned char honguo_metal_start[], honguo_metal_end[];

int prepareMetalProbe(const std::string &root, Scratch &scratch)
{
    std::string path = root + "/.honguo-metal-XXXXXX";
    int fd = mkstemp(path.data());
    if (fd < 0) return errno;
    scratch.guestProbe = path;
    const size_t length = reinterpret_cast<uintptr_t>(honguo_metal_end) -
        reinterpret_cast<uintptr_t>(honguo_metal_start);
    size_t offset = 0;
    int error = 0;
    while (offset < length) {
        ssize_t bytes = write(fd, honguo_metal_start + offset, length - offset);
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes <= 0) {
            error = bytes < 0 ? errno : EIO;
            break;
        }
        offset += static_cast<size_t>(bytes);
    }
    if (!error && fchmod(fd, 0500)) error = errno;
    if (close(fd) && !error) error = errno;
    return error;
}
#endif

int arguments(const Request &request, const char *dir, Scratch &scratch, std::vector<std::string> &args)
{
    const std::string system = std::string(dir) + "/macos";
    std::string root = system + "/root";
    if (request.mode != Mode::Desktop) {
        std::string path = std::string(dir) + "/ikernel-XXXXXX";
        if (!mkdtemp(path.data())) return errno;
        scratch.path = path;
    }
    if (request.mode == Mode::Fixture) {
#ifdef HONGUO_TEST_ROOT
        root = scratch.path + "/root";
        if (mkdir(root.c_str(), 0700)) return errno;
        if (int error = honguo_make_test_root(root.c_str())) return error;
#else
        return ENOTSUP;
#endif
    }
    args = {"ikernel", "--root", root, "--panel-port", "0"};
    if (access((root + "/usr/lib/dyld").c_str(), R_OK)) return errno;
    if (request.mode == Mode::Desktop) {
        if (request.width < 800 || request.height < 600 || request.width > 4096 ||
            request.height > 4096 || request.width * request.height > 8294400 ||
            request.ppi < 120 || request.ppi > 1000) return EINVAL;
        if (system.size() + 12 >= 108) return ENAMETOOLONG;
#ifdef HONGUO_VGPU
        args.insert(args.end(), {"--gpu", system + "/gpu.sock"});
#endif
#ifdef HONGUO_TEST_ROOT
        if (request.traceGuest[0]) {
            if (request.traceGuest[sizeof request.traceGuest - 1]) return EINVAL;
            const bool cpu = request.timeIpcOnly && access((system + "/cpu_profile").c_str(), F_OK) == 0;
            const char *kinds = cpu ? "frames,cpu" :
                (request.timeIpcOnly ? "frames,waits" : "load,frames,enter,trap");
            args.insert(args.end(), {"--log", kinds, "--only", request.traceGuest});
        } else {
            // kLoad traces individual IPC rights and enables resident page
            // scans during fork. Keep it for explicit diagnostic sessions.
            args.insert(args.end(), {"--log", "frames"});
        }
#endif
        args.insert(args.end(), {"--panel-socket", system + "/panel.sock", "--audio-socket",
            system + "/audio.sock", "--panel", std::to_string(request.width) + "x" +
            std::to_string(request.height) + "@" + std::to_string(request.ppi),
            "--touch-rotate", "0"});
        if (access((system + "/home_cores").c_str(), F_OK) == 0) {
            args.push_back("--home-cores");
        }
        if (FILE *spin = fopen((system + "/rcv_spin_us").c_str(), "r")) {
            char buf[32] = {};
            if (fgets(buf, sizeof buf, spin)) {
                char *end = nullptr;
                long us = strtol(buf, &end, 10);
                if (end != buf && us >= 0 && us <= 10000) {
                    args.insert(args.end(), {"--rcv-spin", std::to_string(us)});
                }
            }
            fclose(spin);
        }
        args.push_back("/sbin/launchd");
#if defined(HONGUO_TEST_ROOT) && defined(HONGUO_VGPU)
    } else if (request.mode == Mode::Metal) {
        if (int error = prepareMetalProbe(root, scratch)) return error;
        args.insert(args.end(), {"--gpu", system + "/gpu.sock", "--scratch", scratch.path,
            "--log", "missing,vm", scratch.guestProbe.substr(root.size())});
#endif
    } else if (request.mode == Mode::Shell) {
        // Exercise exec, spawned processes, libpthread and system metadata.
        // No user-provided string is ever interpreted by the shell.
        args.insert(args.end(), {"--scratch", scratch.path, "--log", "load", "/bin/sh", "-c",
            "/usr/bin/uname -srm && /usr/bin/sw_vers -productVersion && /bin/echo 'Honguo macOS shell'"});
    } else {
#ifdef HONGUO_TEST_ROOT
        const char *logging = request.mode == Mode::Echo ? "load,trap" : "load";
#else
        const char *logging = "load";
#endif
        args.insert(args.end(), {"--scratch", scratch.path, "--log", logging,
            request.mode == Mode::Fixture ? HONGUO_GUEST_PROGRAM : "/bin/echo", HONGUO_GUEST_ARGUMENT});
    }
    return 0;
}

// The app's IPC and ability descriptors must not become guest descriptors.
void closeInherited()
{
    DIR *dir = opendir("/proc/self/fd");
    if (dir) {
        while (dirent *item = readdir(dir)) {
            const int fd = atoi(item->d_name);
            if (fd > 2 && fd != dirfd(dir) && !runtime_fd::remember(fd)) close(fd);
        }
        closedir(dir);
    } else {
        const long limit = sysconf(_SC_OPEN_MAX);
        for (long fd = 3; fd < limit; ++fd)
            if (!runtime_fd::remember(static_cast<int>(fd))) close(static_cast<int>(fd));
    }
}

struct Channel {
    int fds[2] = {-1, -1};
#ifdef HONGUO_TEST_ROOT
    DebugTrace diagnostics;
#endif
    int openPipe()
    {
        if (pipe2(fds, O_CLOEXEC)) return errno;
        if (fcntl(fds[0], F_SETFL, O_NONBLOCK) == -1) return errno;
        return 0;
    }
    void closeWriter()
    {
        if (fds[1] >= 0) close(fds[1]);
        fds[1] = -1;
    }
    ~Channel()
    {
        closeWriter();
        if (fds[0] >= 0) close(fds[0]);
    }
    template <size_t N> void drain(char (&tail)[N])
    {
        // Bound each pass so continuously writing guests cannot delay a stop.
        for (int i = 0; i < 16; ++i) {
            char data[4096];
            ssize_t n = read(fds[0], data, sizeof data);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                if (!n) {
                    close(fds[0]);
                    fds[0] = -1;
                }
                break;
            }
#ifdef HONGUO_TEST_ROOT
            diagnostics.record(data, n);
#endif
            const size_t count = std::min(static_cast<size_t>(n), N - 1);
            const size_t old = strlen(tail);
            const size_t keep = std::min(old, N - 1 - count);
            memmove(tail, tail + old - keep, keep);
            memcpy(tail + keep, data + n - count, count);
            tail[keep + count] = 0;
        }
    }
};

void publish(int fd, const Report &report)
{
    send(fd, &report, sizeof report, MSG_NOSIGNAL | MSG_DONTWAIT);
}

int desktopMemory(pressure::Monitor &monitor, Report &report, Channel *log, bool trace,
                  int *nextSampleMs = nullptr)
{
    pressure::Memory mem;
    const int error = pressure::sample(mem);
    if (error) {
        snprintf(report.phase, sizeof report.phase, "memory-sample");
        return error;
    }
    const char *reason = monitor.reason(mem);
    const bool stop = reason != nullptr;
    if (stop) snprintf(report.phase, sizeof report.phase, "%s", reason);
    if (nextSampleMs) {
        constexpr uint64_t mib = 1024;
        const auto &lim = monitor.limits;
        const auto growth = mem.tables > monitor.initialTables ? mem.tables - monitor.initialTables : 0;
        const bool availOk = !lim.minAvailableMiB || mem.available >= lim.minAvailableMiB * mib * 2;
        const bool freeOk = !lim.minFreeMiB || mem.free >= lim.minFreeMiB * mib * 2;
        const bool tablesOk = !lim.maxPageTablesMiB || mem.tables < (lim.maxPageTablesMiB * mib * 4) / 5;
        const bool growthOk = !lim.maxPageTableGrowthMiB || growth < (lim.maxPageTableGrowthMiB * mib * 4) / 5;
        *nextSampleMs = (!stop && availOk && freeOk && tablesOk && growthOk) ? 200 : 50;
    }
#ifdef HONGUO_TEST_ROOT
    if (log && (trace || stop)) {
        char line[320];
        const int n = snprintf(line, sizeof line, "host-memory KiB free=%llu available=%llu anon=%llu "
            "shmem=%llu tables=%llu kernel=%llu gpu=%llu cma=%llu stopped=%d reason=%s baseTables=%llu ms=%llu\n",
            static_cast<unsigned long long>(mem.free), static_cast<unsigned long long>(mem.available),
            static_cast<unsigned long long>(mem.anon), static_cast<unsigned long long>(mem.shmem),
            static_cast<unsigned long long>(mem.tables), static_cast<unsigned long long>(mem.kernel),
            static_cast<unsigned long long>(mem.gpu), static_cast<unsigned long long>(mem.cma), stop,
            reason ? reason : "-", static_cast<unsigned long long>(monitor.initialTables),
            monotonicUs() / 1000);
        if (n > 0 && size_t(n) < sizeof line) log->diagnostics.record(line, n);
        const auto &limits = monitor.limits;
        const int count = snprintf(line, sizeof line,
            "host-limits revision=%d minFreeMiB=%u minAvailableMiB=%u maxPageTablesMiB=%u maxPageTableGrowthMiB=%u\n",
            report.memory.revision, limits.minFreeMiB, limits.minAvailableMiB, limits.maxPageTablesMiB,
            limits.maxPageTableGrowthMiB);
        if (count > 0 && size_t(count) < sizeof line) log->diagnostics.record(line, count);
        if (const auto *h = cache_text::history) {
            const int size = h->observe
                ? snprintf(line, sizeof line, "host-text forks=%u copies=%u repeats=%u warmed=%u\n",
                    h->forks.load(), h->copies.load(), h->repeats.load(), h->warmed.load())
                : snprintf(line, sizeof line, "host-text forks=%u warmed=%u windows=%u packed=%u activated=%u\n",
                    h->forks.load(), h->warmed.load(), h->warmWindows.load(), h->packed.load(),
                    h->activated.load());
            if (size > 0 && size_t(size) < sizeof line) log->diagnostics.record(line, size);
        }
    }
#else
    (void)log;
    (void)trace;
#endif
    return stop ? ENOMEM : 0;
}

int run(int fd, const Request &request, const char *dir, Entry entry, Report &report)
{
#ifdef HONGUO_TEST_ROOT
    const bool detailed = request.mode != Mode::Desktop || (request.traceGuest[0] && !request.timeIpcOnly);
    FaultStats faults(detailed);
#else
    constexpr bool detailed = false;
#endif
    Scratch scratch;
    std::vector<std::string> args;
    if (int error = arguments(request, dir, scratch, args)) return error;
    std::vector<char *> argv;
    for (auto &arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    Channel output, log;
    if (int error = output.openPipe()) return error;
    if (int error = log.openPipe()) return error;
    pressure::Monitor monitor{request.limits};
    if (request.mode == Mode::Desktop) {
        if (!request.limits.valid()) return EINVAL;
        report.memory.limits = monitor.limits;
#ifdef HONGUO_TEST_ROOT
        log.diagnostics.beginTrace(std::string(dir) + "/honguo-boot.log");
#endif
        if (int error = desktopMemory(monitor, report, &log, true)) return error;
    }
#ifdef HONGUO_TEST_ROOT
    if (request.mode == Mode::Fixture) log.diagnostics.beginTrace(std::string(dir) + "/honguo-fixture.log");
#endif
    cache_text::Session textCache(request.mode == Mode::Desktop, detailed);
    const pid_t owner = getpid();
    const pid_t pid = fork();
    if (pid < 0) return errno;
    if (pid == 0) {
        if (request.mode == Mode::Desktop) panelPeer.capture(fd);
        int input = open("/dev/null", O_RDONLY);
        if (setpgid(0, 0) || dup2(input, 0) < 0 || dup2(output.fds[1], 1) < 0 ||
            dup2(log.fds[1], 2) < 0) _exit(125);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != owner) _exit(125);
        textCache.child();
        closeInherited();
        if (request.mode == Mode::Desktop || request.mode == Mode::Shell) {
            if (int error = runtime_fd::probeCallbacks()) {
                dprintf(2, "native descriptor setup failed (%d)\n", error);
                _exit(125);
            }
#ifdef HONGUO_TEST_ROOT
            dprintf(2, "host-runtime reserved=%llx connectedHints=%llx\n",
                    static_cast<unsigned long long>(runtime_fd::callbackSlots),
                    static_cast<unsigned long long>(runtime_fd::candidates.load()));
#endif
        }
        _exit(entry(static_cast<int>(args.size()), argv.data()));
    }
    output.closeWriter();
    log.closeWriter();
#ifdef HONGUO_TEST_ROOT
    if (request.mode == Mode::Metal) log.diagnostics.beginTrace(std::string(dir) + "/honguo-metal.log");
#endif
    report.pid = pid;
    report.stage = Stage::Running;
    publish(fd, report);
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::seconds(request.mode == Mode::Fixture ? 60 : 240);
    auto nextSample = Clock::now();
    auto nextTrace = nextSample;
#ifdef HONGUO_TEST_ROOT
    auto nextReport = Clock::now() + std::chrono::seconds(2);
#endif
    int error = 0;
    int status = 0;
    rusage usage{};
    while (true) {
        siginfo_t ended{};
        if (waitid(P_PID, pid, &ended, WEXITED | WNOHANG | WNOWAIT) < 0) {
            if (errno == EINTR) continue;
            return errno;
        }
        if (ended.si_pid == pid) break;
        pollfd events[] = {{fd, POLLIN, 0}, {output.fds[0], POLLIN, 0}, {log.fds[0], POLLIN, 0}};
        int ready = poll(events, 3, request.mode == Mode::Desktop ? 50 : 100);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) error = errno;
        if (events[1].revents) output.drain(report.output);
        if (events[2].revents) log.drain(report.diagnostic);
        if (events[0].revents) {
#ifdef HONGUO_TEST_ROOT
            LimitsUpdate change;
            if (request.mode == Mode::Desktop && events[0].revents == POLLIN &&
                recv(fd, &change, sizeof change, MSG_TRUNC | MSG_DONTWAIT) == sizeof change &&
                change.revision > 0 && change.limits.valid()) {
                monitor.limits = change.limits;
                report.memory = change;
                publish(fd, report);
                nextSample = nextTrace = Clock::now();
            } else
#endif
            {
                error = ECANCELED;
            }
        }
        if (!error && request.mode == Mode::Desktop && Clock::now() >= nextSample) {
            const auto now = Clock::now();
            int sampleMs = 50;
            error = desktopMemory(monitor, report, &log, now >= nextTrace, &sampleMs);
            if (now >= nextTrace) nextTrace = now + std::chrono::seconds(1);
            nextSample = now + std::chrono::milliseconds(sampleMs);
        }
#ifdef HONGUO_TEST_ROOT
        if (request.mode == Mode::Desktop && Clock::now() >= nextReport) {
            publish(fd, report);
            nextReport = Clock::now() + std::chrono::seconds(2);
        }
#endif
        if (request.mode != Mode::Desktop && Clock::now() > deadline) error = ETIMEDOUT;
        if (error) break;
    }
    // Clean up the session group before reaping its leader, even on a
    // normal exit. The unreaped child keeps its PID from being reused.
    kill(-pid, SIGKILL);
    if (error) kill(pid, SIGKILL);
    while (wait4(pid, &status, 0, &usage) < 0) {
        if (errno != EINTR) return errno;
    }
    if (output.fds[0] >= 0) output.drain(report.output);
    if (log.fds[0] >= 0) log.drain(report.diagnostic);
    if (WIFEXITED(status)) report.exitCode = WEXITSTATUS(status);
    if (WIFSIGNALED(status)) report.signal = WTERMSIG(status);
    if (usage.ru_maxrss > 0) report.peakRssKiB = usage.ru_maxrss;
#ifdef HONGUO_TEST_ROOT
    if (request.mode == Mode::Desktop) {
        // Only wait4 knows the leader's status. Its supervisor returns
        // normally after sending this report, including after a crash.
        char line[224];
        const int n = snprintf(line, sizeof line, "\nhost-session-end ms=%llu leader=%d exit=%d "
            "signal=%d supervisorError=%d phase=%s peakRssKiB=%llu cleanup=%s\n",
            monotonicUs() / 1000, pid, report.exitCode, report.signal, error,
            report.phase[0] ? report.phase : "-", static_cast<unsigned long long>(report.peakRssKiB),
            error ? "requested" : "after-exit");
        if (n > 0 && size_t(n) < sizeof line) log.diagnostics.record(line, n);
    }
#endif
    if (error) return error;
    if (report.signal) {
#ifdef HONGUO_TEST_ROOT
        faults.describe(report);
#endif
        return EINTR;
    }
    if (request.mode == Mode::Fixture)
        return report.exitCode == HONGUO_GUEST_EXIT && !strcmp(report.output, HONGUO_GUEST_ARGUMENT) ? 0 : EPROTO;
    if (request.mode == Mode::Echo && strcmp(report.output, HONGUO_GUEST_ARGUMENT "\n")) return EPROTO;
    if (request.mode == Mode::Shell && strcmp(report.output,
        "Darwin 27.2.0 arm64\n27.2.1\nHonguo macOS shell\n")) return EPROTO;
    if (request.mode == Mode::Metal && !report.exitCode &&
        strcmp(report.output, "device queue submitted readback OK\n")) return EPROTO;
    return report.exitCode == 0 ? 0 : EIO;
}

} // namespace

void supervise(int fd, const char *filesDir, Entry entry)
{
    Request request{};
    Report report;
    pollfd control{fd, POLLIN, 0};
    if (poll(&control, 1, 10000) <= 0 ||
        recv(fd, &request, sizeof request, MSG_TRUNC | MSG_DONTWAIT) != sizeof request ||
        !isGuestMode(request.mode)) return;
    report.error = run(fd, request, filesDir, entry, report);
    report.stage = report.error ? Stage::Failed : Stage::Exited;
    publish(fd, report);
}

} // namespace honguo
