#pragma once

#include <cstdint>

namespace honguo {

inline constexpr char kControl[] = "honguoSession";
inline constexpr char kChild[] = "libhonguo_ikernel.so:RunHonguoSession";
enum class Mode : int32_t { Fixture = 1, Echo, Desktop };
enum class Stage : int32_t { Preparing, Running, Stopping, Exited, Failed };

struct Request {
    Mode mode;
    uint32_t width;
    uint32_t height;
};

struct Report {
    Stage stage = Stage::Preparing;
    int32_t error = 0;
    int32_t exitCode = -1;
    int32_t signal = 0;
    int32_t pid = -1;
    char output[128]{};
    char diagnostic[512]{};
};

// A fresh process is required for each entry into the kernel.
using Entry = int (*)(int argc, char **argv);
void supervise(int fd, const char *filesDir, Entry entry);

} // namespace honguo
