// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace honguo::runtime_fd {

// The native runtime keeps its HiLog socket by number. A guest exec
// replaces the Mach-O image inside this same host process, so closing
// that socket can redirect later runtime writes into a guest pipe.
inline constexpr char destination[] = "/dev/unix/socket/hilogInput";

inline bool matches(const sockaddr_un& peer, socklen_t size)
{
    constexpr size_t offset = offsetof(sockaddr_un, sun_path);
    if (peer.sun_family != AF_UNIX || size < offset + sizeof destination - 1 || size > sizeof peer)
        return false;
    return strnlen(peer.sun_path, size - offset) == sizeof destination - 1 &&
           memcmp(peer.sun_path, destination, sizeof destination - 1) == 0;
}

inline bool connected(int fd)
{
    if (fd < 0) return false;
    const int saved = errno;
    sockaddr_un peer{};
    socklen_t length = sizeof peer;
    int r;
    do { r = getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &length); } while (r && errno == EINTR);
    bool match = !r && matches(peer, length);
    if (match) {
        int type;
        length = sizeof type;
        do { r = getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &length); } while (r && errno == EINTR);
        match = !r && type == SOCK_DGRAM;
    }
    errno = saved;
    return match;
}

// Only a hint for fast guest I/O. There may be separate connections
// from libc and the application. Aliases and recycled numbers still
// require a peer check, even when the hint was inherited across fork.
inline std::atomic<uint64_t> candidates{0};
inline uint64_t hint(int fd) { return uint64_t{1} << (fd & 63); }

// A native child may have inherited *no* socket but still have an
// atfork callback writing through a cached number. Keep only the slots
// touched by that callback during startup (see runtime_probe.h). O_PATH
// reproduces EBADF on read/write without redirecting native diagnostics
// into the guest. A guest dup2 to such a slot is currently unavailable:
// supporting that case needs separate guest and host descriptor tables.
inline constexpr int probeLimit = 64;
inline uint64_t callbackSlots = 0;
inline struct stat marker{};

inline bool placeholder(int fd)
{
    const int saved = errno;
    const int flags = fcntl(fd, F_GETFL);
    struct stat now{};
    const bool same = flags >= 0 && (flags & O_PATH) && !fstat(fd, &now) &&
                      marker.st_dev == now.st_dev && marker.st_ino == now.st_ino;
    errno = saved;
    return same;
}

inline bool reserved(int fd)
{
    return fd >= 3 && fd < probeLimit && (callbackSlots & hint(fd)) && placeholder(fd);
}

// Run single-threaded. Some callbacks also close their slot on the
// first fork. Never overwrite an fd already occupied in the child.
inline int protectCallbacks()
{
    const int saved = errno;
    int error = 0;
    for (uint64_t set = callbackSlots; set; set &= set - 1) {
        int fd = __builtin_ctzll(set);
        if (fcntl(fd, F_GETFD) >= 0 || errno != EBADF) continue;
        int tmp = open("/dev/null", O_PATH | O_CLOEXEC);
        if (tmp < 0) { error = errno; break; }
        if (fstat(tmp, &marker)) { error = errno; close(tmp); break; }
        if (tmp == fd) continue;
        const int copy = fcntl(tmp, F_DUPFD_CLOEXEC, fd);
        if (copy < 0) error = errno;
        else if (copy != fd) close(copy);
        close(tmp);
        if (error) break;
    }
    errno = saved;
    return error;
}

inline bool remember(int fd)
{
    if (reserved(fd)) return true;
    if (!connected(fd)) return false;
    candidates.fetch_or(hint(fd), std::memory_order_relaxed);
    return true;
}

inline bool owns(int fd)
{
    return reserved(fd) ||
           (fd >= 0 && (candidates.load(std::memory_order_relaxed) & hint(fd)) && connected(fd));
}

inline void discover()
{
    const int saved = errno;
    if (DIR* dir = opendir("/proc/self/fd")) {
        while (auto* item = readdir(dir)) {
            if (item->d_name[0] < '0' || item->d_name[0] > '9') continue;
            int fd = atoi(item->d_name);
            if (fd != dirfd(dir)) remember(fd);
        }
        closedir(dir);
    }
    errno = saved;
}

// OHOS can open a new log socket during the first guest trap after a
// fork or exec. In particular, xpcproxy may start with stderr closed
// and later install it with dup2. Keep the *vacant* standard slots out
// of the host allocator for the transition only. O_PATH gives the
// placeholders no read or write access. Existing guest fds are untouched.
inline std::atomic<unsigned> temporary{0};

inline void beginTransition()
{
    if (callbackSlots) (void)protectCallbacks();
    const int saved = errno;
    unsigned held = 0;
    for (int fd = 0; fd < 3; ++fd) {
        if (fcntl(fd, F_GETFD) >= 0 || errno != EBADF) continue;
        int tmp = open("/dev/null", O_PATH | O_CLOEXEC);
        if (tmp < 0) break;
        if (tmp != fd || (!held && fstat(tmp, &marker))) {
            close(tmp);
            break;
        }
        held |= 1u << fd;
    }
    if (held) temporary.fetch_or(held, std::memory_order_release);
    errno = saved;
}

// Called before any spawn file action or the first BSD operation in the
// new image. Restore vacancies, including the lowest free fd for open.
// Do not close a real file if the runtime already replaced a placeholder.
inline void finishTransition()
{
    if (!temporary.load(std::memory_order_relaxed)) return;
    const unsigned held = temporary.exchange(0, std::memory_order_acquire);
    if (!held) return;
    const int saved = errno;
    discover();
    for (int fd = 0; fd < 3; ++fd) {
        if (!(held & (1u << fd))) continue;
        if (placeholder(fd)) close(fd);
    }
    errno = saved;
}

} // namespace honguo::runtime_fd
