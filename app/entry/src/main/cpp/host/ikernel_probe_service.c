// SPDX-License-Identifier: GPL-3.0-or-later
#include "ikernel_probe.h"

#include <AbilityKit/native_child_process.h>
#include <string.h>
#include <unistd.h>

void RunIkernelHostProbe(NativeChildProcess_Args args)
{
    const NativeChildProcess_Fd *fd = args.fdList.head;
    if (fd == NULL || fd->fdName == NULL || strcmp(fd->fdName, IKERNEL_PROBE_FD_NAME) != 0 || fd->fd < 0) {
        return;
    }
    ikernel_probe_run(fd->fd);
    close(fd->fd);
}
