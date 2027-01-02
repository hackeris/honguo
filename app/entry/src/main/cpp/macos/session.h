#pragma once

#include "memory_limits.h"
#include <cstdint>

namespace honguo {

inline constexpr char kControl[] = "honguoSession";
inline constexpr char kChild[] = "libhonguo_ikernel.so:RunHonguoSession";
inline constexpr char kImage[] = "macImage";
inline constexpr char kInstaller[] = "libhonguo_installer.so:RunHonguoInstaller";
inline constexpr char kRefresh[] = "libhonguo_installer.so:RunHonguoRefresh";
enum class Mode : int32_t { Fixture = 1, Echo, Desktop, Install, Shell, Graphics, Metal };
inline bool needsGraphics(Mode mode)
{
    return mode == Mode::Desktop || mode == Mode::Metal;
}
inline bool isGuestMode(Mode mode)
{
#if defined(HONGUO_TEST_ROOT) && defined(HONGUO_VGPU)
    if (mode == Mode::Metal) return true;
#endif
    return mode == Mode::Fixture || mode == Mode::Echo || mode == Mode::Desktop || mode == Mode::Shell;
}
inline bool isSessionMode(Mode mode)
{
#ifdef HONGUO_TEST_ROOT
    if (mode == Mode::Graphics) return true;
#endif
    return isGuestMode(mode);
}
int startGraphics(int fd, uint16_t directWidth, uint16_t directHeight); // takes ownership
void stopGraphicsWindow();
void setGraphicsWindow(uint64_t id);
inline constexpr uint32_t kGraphicsAttachWindow = 2;
inline constexpr uint32_t kGraphicsDetachWindow = 3;
enum class Stage : int32_t { Preparing, Running, Stopping, Exited, Failed };

struct Request {
    Mode mode;
    uint32_t width;
    uint32_t height;
    uint32_t ppi = 0;
    MemoryLimits limits{};
    char traceGuest[128]{};
    int32_t timeIpcOnly = 0;
    int32_t leanServices = 0;
};

struct GraphicsRequest {
    Mode mode;
    char dir[512];
    uint16_t directWidth = 0;
    uint16_t directHeight = 0;
};

struct Report {
    Stage stage = Stage::Preparing;
    int32_t error = 0;
    int32_t exitCode = -1;
    int32_t signal = 0;
    int32_t pid = -1;
    uint64_t peakRssKiB = 0;
    uint64_t bytes = 0;
    uint64_t files = 0;
    char phase[24]{};
    char output[128]{};
    // Preserve the syscall immediately preceding a full guest register dump.
    char diagnostic[2560]{};
    LimitsUpdate memory{};
};

// A fresh process is required for each entry into the kernel.
using Entry = int (*)(int argc, char **argv);
void supervise(int fd, const char *filesDir, Entry entry);

} // namespace honguo
