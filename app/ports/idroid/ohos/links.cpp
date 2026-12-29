// SPDX-License-Identifier: GPL-3.0-or-later
// Companion to installer/links.go. Targets remain inside ikernel's existing
// resolver. These wrappers never make the host follow a guest symlink.
#include "link_flags.h"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

extern "C" {
int __real_lstat(const char *, struct stat *);
int __real_fstat(int, struct stat *);
int __real_fstatat(int, const char *, struct stat *, int);
ssize_t __real_readlink(const char *, char *, size_t);
ssize_t __real_readlinkat(int, const char *, char *, size_t);
}

namespace {
constexpr char attribute[] = "user.idroid.symlink";
constexpr size_t maxTarget = 4095;

ssize_t targetAt(int dir, const char *path, char *buf, size_t len)
{
    if (path && (*path == '/' || dir == AT_FDCWD))
        return lgetxattr(path, attribute, buf, len);
    // O_PATH descriptors cannot use fgetxattr. /proc/self/fd refers to
    // the same pinned inode, even after a rename or unlink.
    const bool self = !path || !*path;
    if (self) {
        const auto n = fgetxattr(dir, attribute, buf, len);
        if (n >= 0 || errno != EBADF) return n;
    }
    char name[PATH_MAX];
    const int n = snprintf(name, sizeof name, "/proc/self/fd/%d%s%s", dir, self ? "" : "/", self ? "" : path);
    if (n < 0 || static_cast<size_t>(n) >= sizeof name) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return self ? getxattr(name, attribute, buf, len) : lgetxattr(name, attribute, buf, len);
}

void decorate(int dir, const char *path, struct stat *st)
{
    if (!S_ISREG(st->st_mode) || st->st_size) return;
    const int saved = errno;
    auto length = targetAt(dir, path, nullptr, 0);
    if (length > 0 && static_cast<size_t>(length) <= maxTarget) {
        st->st_mode = S_IFLNK | 0777;
        st->st_size = length;
    }
    errno = saved;
}

ssize_t readTarget(int dir, const char *path, char *out, size_t size, int original)
{
    char target[maxTarget];
    auto n = targetAt(dir, path, target, sizeof target);
    if (n <= 0 || memchr(target, 0, static_cast<size_t>(n))) {
        errno = original;
        return -1;
    }
    const size_t copied = std::min(static_cast<size_t>(n), size);
    memcpy(out, target, copied);
    return static_cast<ssize_t>(copied);
}
} // namespace

// fwprep's ensureMacApplicationsLinks builds compatibility links for guests
// whose Finder cannot merge the Data and System folders. The Finder in the
// current macOS image lists both. Preserve open/readlink and all user files.
uint32_t honguo::links::defaultFlags(const char *root, size_t length, const char *path, int fd)
{
    constexpr char prefix[] = "/Applications/";
    if (!length || strncmp(path, root, length) || strncmp(path + length, prefix, sizeof prefix - 1)) return 0;
    std::string_view name(path + length + sizeof prefix - 1);
    constexpr std::string_view utilities{"Utilities/"};
    const bool utility = name.substr(0, utilities.size()) == utilities;
    if (utility) name.remove_prefix(utilities.size());
    if (name.size() <= 4 || name.front() == '.' || name.find('/') != name.npos ||
        name.substr(name.size() - 4) != ".app") return 0;

    // Inspect the actual pinned record on getattrlistbulk, even if the
    // path has been replaced since the open. No guest link is followed.
    struct stat st{};
    // In static musl builds even the original lstat may dispatch through
    // the wrapped fstatat. Inspect the physical record exactly once.
    const int rc = fd < 0 ? __real_fstatat(AT_FDCWD, path, &st, AT_SYMLINK_NOFOLLOW)
                          : __real_fstatat(fd, "", &st, AT_EMPTY_PATH);
    if (rc || !S_ISREG(st.st_mode) || st.st_size) return 0;
    char target[NAME_MAX + 64];
    const ssize_t n = fd < 0 ? targetAt(AT_FDCWD, path, target, sizeof target)
                             : targetAt(fd, nullptr, target, sizeof target);
    if (n <= 0) return 0;
    const std::string_view parent = utility ? "../../System/Applications/Utilities/" : "../System/Applications/";
    const std::string_view recorded(target, n);
    if (recorded.substr(0, parent.size()) != parent || recorded.substr(parent.size()) != name) return 0;
    const std::string bundled = std::string(root, length) + "/System" + (path + length);
    constexpr uint32_t hidden = 0x00008000; // Darwin UF_HIDDEN
    return !__real_lstat(bundled.c_str(), &st) && S_ISDIR(st.st_mode) ? hidden : 0;
}

extern "C" int __wrap_lstat(const char *path, struct stat *st)
{
    int rc = __real_lstat(path, st);
    if (!rc) decorate(AT_FDCWD, path, st);
    return rc;
}

extern "C" int __wrap_fstat(int fd, struct stat *st)
{
    int rc = __real_fstat(fd, st);
    if (!rc) decorate(fd, nullptr, st);
    return rc;
}

extern "C" int __wrap_fstatat(int dir, const char *path, struct stat *st, int flags)
{
    int rc = __real_fstatat(dir, path, st, flags);
    if (!rc && (flags & (AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH))) decorate(dir, path, st);
    return rc;
}

extern "C" ssize_t __wrap_readlink(const char *path, char *out, size_t size)
{
    auto rc = __real_readlink(path, out, size);
    if (rc >= 0 || !size || errno != EINVAL) return rc;
    return readTarget(AT_FDCWD, path, out, size, errno);
}

extern "C" ssize_t __wrap_readlinkat(int dir, const char *path, char *out, size_t size)
{
    auto rc = __real_readlinkat(dir, path, out, size);
    if (rc >= 0 || !size || (errno != EINVAL && !(!*path && errno == ENOENT))) return rc;
    return readTarget(dir, path, out, size, errno);
}

extern "C" int __wrap_symlink(const char *target, const char *path)
{
    const size_t len = strnlen(target, maxTarget + 1);
    if (!len || len > maxTarget) {
        errno = len ? ENAMETOOLONG : ENOENT;
        return -1;
    }
    const int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    int rc = fsetxattr(fd, attribute, target, len, XATTR_CREATE);
    int saved = errno;
    if (rc) {
        struct stat created{}, current{};
        if (!__real_fstat(fd, &created) && !__real_lstat(path, &current) &&
            created.st_dev == current.st_dev && created.st_ino == current.st_ino) unlink(path);
    }
    close(fd);
    errno = saved;
    return rc;
}
