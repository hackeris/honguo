#include "session.h"
#include "app_extractor.h"

#include <AbilityKit/native_child_process.h>
#include <BasicServicesKit/time_service.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

extern "C" int HonguoInstall(int image, int control, char *filesDir, char *diagnostic, int capacity,
                             uint32_t width, uint32_t height, uint32_t ppi, int lean, char *timeZone);

// One invocation per process. Go serializes progress and joins its scanner
// before returning, so the terminal message retains the last useful counts.
static honguo::Report lastProgress;

static void updateMemory(honguo::Report &report)
{
    rusage usage{};
    report.peakRssKiB = lastProgress.peakRssKiB;
    if (!getrusage(RUSAGE_SELF, &usage) && usage.ru_maxrss > 0)
        report.peakRssKiB = std::max<uint64_t>(report.peakRssKiB, usage.ru_maxrss);
}

extern "C" void HonguoProgress(int fd, const char *phase, uint64_t bytes, uint64_t files)
{
    honguo::Report report;
    report.stage = honguo::Stage::Running;
    report.pid = getpid();
    report.bytes = bytes;
    report.files = files;
    updateMemory(report);
    snprintf(report.phase, sizeof report.phase, "%s", phase);
    lastProgress = report;
    send(fd, &report, sizeof report, MSG_NOSIGNAL | MSG_DONTWAIT);
}

static void run(NativeChildProcess_Args args, bool refresh)
{
    int control = -1;
    int image = -1;
    for (const auto *item = args.fdList.head; item; item = item->next) {
        if (!item->fdName) continue;
        if (!strcmp(item->fdName, honguo::kControl)) control = item->fd;
        if (!strcmp(item->fdName, honguo::kImage)) image = item->fd;
    }
    if (control < 0 || !args.entryParams || args.entryParams[0] != '/') return;
    honguo::Request request{};
    if (refresh) {
        pollfd input{control, POLLIN, 0};
        if (image >= 0 || poll(&input, 1, 10000) <= 0 ||
            recv(control, &request, sizeof request, MSG_TRUNC | MSG_DONTWAIT) != sizeof request ||
            !honguo::needsGraphics(request.mode)) return;
    }
    HonguoProgress(control, "open", 0, 0);
    char diagnostic[sizeof lastProgress.diagnostic]{};
    char timeZone[128]{};
    if (OH_TimeService_GetTimeZone(timeZone, sizeof timeZone) != TIMESERVICE_ERR_OK) timeZone[0] = 0;
    int error = image < 0 && !refresh ? EBADF : HonguoInstall(image, control, args.entryParams, diagnostic,
                                                              sizeof diagnostic, request.width, request.height,
                                                              request.ppi, request.leanServices, timeZone);
    honguo::Report report = lastProgress;
    updateMemory(report);
    report.error = error;
    if (error) memcpy(report.diagnostic, diagnostic, sizeof diagnostic);
    report.stage = report.error ? honguo::Stage::Failed : honguo::Stage::Exited;
    report.exitCode = report.error ? 1 : 0;
    if (!error) snprintf(report.phase, sizeof report.phase, "%s", refresh ? "ready" : "installed");
    // The terminal packet must survive a full progress queue.
    timeval timeout{10, 0};
    setsockopt(control, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    send(control, &report, sizeof report, MSG_NOSIGNAL);
    close(control);
}

extern "C" __attribute__((visibility("default"))) void RunHonguoInstaller(NativeChildProcess_Args args)
{
    run(args, false);
}

extern "C" __attribute__((visibility("default"))) void RunHonguoRefresh(NativeChildProcess_Args args)
{
    run(args, true);
}

extern "C" int HonguoExtractApps(char *files, char *name, char *identity);

extern "C" __attribute__((visibility("default"))) void RunHonguoExtractor(NativeChildProcess_Args args)
{
    int control = -1;
    for (const auto *item = args.fdList.head; item; item = item->next)
        if (item->fdName && !strcmp(item->fdName, honguo::kControl)) control = item->fd;
    if (control < 0) return;
    honguo::downloads::ExtractRequest request{};
    int32_t result = EINVAL;
    if (args.entryParams && args.entryParams[0] == '/' &&
        recv(control, &request, sizeof request, MSG_TRUNC | MSG_DONTWAIT) == sizeof request &&
        memchr(request.name, 0, sizeof request.name) && memchr(request.identity, 0, sizeof request.identity)) {
        result = HonguoExtractApps(args.entryParams, request.name, request.identity);
    }
    send(control, &result, sizeof result, MSG_NOSIGNAL);
    close(control);
}
