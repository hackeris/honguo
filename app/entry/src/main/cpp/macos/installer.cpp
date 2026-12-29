#include "session.h"

#include <AbilityKit/native_child_process.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

extern "C" int HonguoInstall(int image, int control, char *filesDir);

// One invocation per process. Go serializes progress and joins its scanner
// before returning, so the terminal message retains the last useful counts.
static honguo::Report lastProgress;

static void updateMemory(honguo::Report &report)
{
    rusage usage{};
    if (!getrusage(RUSAGE_SELF, &usage) && usage.ru_maxrss > 0) report.peakRssKiB = usage.ru_maxrss;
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

extern "C" __attribute__((visibility("default"))) void RunHonguoInstaller(NativeChildProcess_Args args)
{
    int control = -1;
    int image = -1;
    for (const auto *item = args.fdList.head; item; item = item->next) {
        if (!item->fdName) continue;
        if (!strcmp(item->fdName, honguo::kControl)) control = item->fd;
        if (!strcmp(item->fdName, honguo::kImage)) image = item->fd;
    }
    if (control < 0 || !args.entryParams || args.entryParams[0] != '/') return;
    HonguoProgress(control, "open", 0, 0);
    int error = image < 0 ? EBADF : HonguoInstall(image, control, args.entryParams);
    honguo::Report report = lastProgress;
    updateMemory(report);
    report.error = error;
    report.stage = report.error ? honguo::Stage::Failed : honguo::Stage::Exited;
    report.exitCode = report.error ? 1 : 0;
    if (!error) snprintf(report.phase, sizeof report.phase, "%s", "installed");
    // The terminal packet must survive a full progress queue.
    timeval timeout{10, 0};
    setsockopt(control, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    send(control, &report, sizeof report, MSG_NOSIGNAL);
    close(control);
}
