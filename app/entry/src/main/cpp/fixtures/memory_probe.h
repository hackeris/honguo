#ifndef DARWIN_FIXTURE_MEMORY_PROBE_H
#define DARWIN_FIXTURE_MEMORY_PROBE_H

#include <stdint.h>

#define MEMORY_PROBE_FD_NAME "darwinMemoryProbe"

enum {
    MEMORY_PROBE_PATH = 1u << 0,
    MEMORY_PROBE_MACH = 1u << 1,
    MEMORY_PROBE_CROSS_PAGE = 1u << 2,
    MEMORY_PROBE_BAD_READ = 1u << 3,
    MEMORY_PROBE_BAD_WRITE = 1u << 4,
    MEMORY_PROBE_PARTIAL_WRITE = 1u << 5,
    MEMORY_PROBE_PEER_CLOSED = 1u << 6,
    MEMORY_PROBE_ALL = (1u << 7) - 1,
};

struct memory_probe_result {
    const char *stage;
    int status;
    uint32_t checks;
    int32_t target_pid;
};

struct memory_probe_result memory_probe_server(int socket_fd, int32_t target_pid);
int memory_probe_target(int socket_fd);

#endif
