#include "session.h"

#include <AbilityKit/native_child_process.h>
#include <cstring>
#include <unistd.h>

int honguo_ikernel_main(int argc, char **argv);

extern "C" __attribute__((visibility("default"))) void RunHonguoSession(NativeChildProcess_Args args)
{
    const auto *link = args.fdList.head;
    if (!link || link->fd < 0 || !link->fdName || strcmp(link->fdName, honguo::kControl) ||
        !args.entryParams || args.entryParams[0] != '/') return;
    honguo::supervise(link->fd, args.entryParams, honguo_ikernel_main);
    close(link->fd);
}
