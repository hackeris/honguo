#ifndef HONGUO_IKERNEL_PROBE_H
#define HONGUO_IKERNEL_PROBE_H

#include <stdint.h>

#define IKERNEL_PROBE_FD_NAME "ikernelProbe"

enum ikernel_probe_stage {
    IKERNEL_PROBE_PAGES = 0,
    IKERNEL_PROBE_FORK,
    IKERNEL_PROBE_SIGNAL,
    IKERNEL_PROBE_SECCOMP,
    IKERNEL_PROBE_GUEST,
    IKERNEL_PROBE_HOST,
    IKERNEL_PROBE_DONE,
};

struct ikernel_probe_report {
    int32_t stage;
    int32_t error;
};

void ikernel_probe_run(int fd);

#endif
