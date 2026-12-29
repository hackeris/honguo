#include "ikernel_root.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

extern const unsigned char honguo_guest_executable[16384];
extern const unsigned char honguo_guest_bootstrap[16384];
extern const unsigned char honguo_guest_empty_cache[16384];

static int create_file(int root, const char *name, const void *bytes, size_t size, mode_t mode)
{
    int fd = openat(root, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (fd < 0) return errno;
    size_t done = 0;
    while (done < size) {
        ssize_t n = write(fd, (const unsigned char *)bytes + done, size - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            int error = n < 0 ? errno : EIO;
            close(fd);
            return error;
        }
        done += (size_t)n;
    }
    return close(fd) < 0 ? errno : 0;
}

int honguo_make_test_root(const char *root)
{
    int dir = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0) return errno;
    static const char *const folders[] = {
        "bin", "usr", "usr/lib", "System", "System/Library", "System/Library/Caches",
        "System/Library/Caches/idroid", "System/Library/Caches/com.apple.dyld"
    };
    int error = 0;
    for (size_t i = 0; !error && i < sizeof folders / sizeof *folders; ++i) {
        if (mkdirat(dir, folders[i], 0700) != 0) error = errno;
    }
    static const char identity[] = "machine=MacBookAir10,1\nboard=J313AP\nos_build=26B131\nos_version=27.2.1\n";
    if (!error) error = create_file(dir, "System/Library/Caches/idroid/identity",
        identity, sizeof identity - 1, 0600);
    if (!error) error = create_file(dir, "System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e",
        honguo_guest_empty_cache, sizeof honguo_guest_empty_cache, 0600);
    if (!error) error = create_file(dir, "usr/lib/dyld", honguo_guest_bootstrap, sizeof honguo_guest_bootstrap, 0700);
    if (!error) error = create_file(dir, "bin/honguo", honguo_guest_executable, sizeof honguo_guest_executable, 0700);
    close(dir);
    return error;
}
