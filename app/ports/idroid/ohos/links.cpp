// SPDX-License-Identifier: GPL-3.0-or-later
// Companion to installer/links.go. Targets remain inside ikernel's existing
// resolver. These wrappers never make the host follow a guest symlink.
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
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
