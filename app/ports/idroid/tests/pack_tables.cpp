// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone 4 KiB Linux/OHOS probe. No Guest, executable code or device files.
#include "ohos/cache_pack.h"
#include <cstdio>
#include <cstdlib>
#include <sys/wait.h>

using namespace honguo::cache_text;

static int tables()
{
    FILE *file = fopen("/proc/self/status", "r");
    if (!file) return -1;
    char line[256];
    int value = -1;
    while (fgets(line, sizeof line, file))
        if (sscanf(line, "VmPTE: %d", &value) == 1) break;
    fclose(file);
    return value;
}

static constexpr unsigned destinations = 158, total = 2744;
static unsigned count(unsigned i)
{
    return total / destinations + (i < total % destinations);
}

static int child(bool move)
{
    const int inherited = tables();
    if (inherited < 0) return 1;
    if (move) {
        for (unsigned i = 0; i < destinations; ++i) {
            const size_t index = i * Pack::span;
            size_t first = 0;
            if (pack.activate(index, first, [](size_t) { return true; }) != count(i) ||
                first != index) return 2;
            auto p = reinterpret_cast<const unsigned char *>(base + index * page);
            if (p[0] != i || p[count(i) * page - 1] != i) return 3;
        }
    }
    const int beforeReset = tables();
    pack.reset();
    const int afterReset = tables();
    printf("move=%d inherited=%d beforeReset=%d afterReset=%d KiB\n",
           move, inherited, beforeReset, afterReset);
    return beforeReset < 0 || afterReset < 0;
}

int main()
{
    if (sysconf(_SC_PAGESIZE) != 4096) return 77;
    // Reserve the entire destination without replacing any existing mapping.
    const size_t bytes = destinations * Pack::span * page;
    void *hint = reinterpret_cast<void *>(base);
    void *dest = mmap(hint, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (dest != hint) return 77;
    setvbuf(stdout, nullptr, _IONBF, 0);
    const int empty = tables();
    if (empty < 0) return 77;
    for (unsigned i = 0; i < destinations; ++i) {
        if (!pack.append(i * Pack::span, count(i), [i](void *p) {
                memset(p, i, count(i) * page);
                return mprotect(p, count(i) * page, PROT_READ) == 0;
            })) return 4;
    }
    printf("pages=%u windows=%u empty=%d packed=%d KiB\n", total, destinations, empty, tables());
    for (int mode = 0; mode < 2; ++mode) {
        const pid_t pid = fork();
        if (pid < 0) return 5;
        if (!pid) _exit(child(mode));
        int status;
        if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) return 6;
    }
    pack.reset();
    printf("parentReset=%d KiB\n", tables());
    return munmap(dest, bytes) != 0;
}
