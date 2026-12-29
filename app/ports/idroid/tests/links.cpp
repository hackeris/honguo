// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>


int main()
{
    char pattern[] = "/tmp/honguo-link-XXXXXX";
    char *dir = mkdtemp(pattern);
    assert(dir && !chdir(dir));
    int dfd = open(".", O_DIRECTORY | O_RDONLY);
    assert(dfd >= 0);
    struct stat st{};
    char out[128]{};
    // An empty file is not a symlink. An installer record is.
    int file = open("image", O_RDWR | O_CREAT | O_EXCL, 0600);
    assert(file >= 0);
    assert(!lstat("image", &st) && S_ISREG(st.st_mode));
    assert(readlink("image", out, 32) < 0 && errno == EINVAL);
    const char value[] = "../Volumes/Preboot/Cryptexes/OS";
    assert(!fsetxattr(file, "user.idroid.symlink", value, sizeof value - 1, XATTR_CREATE));
    assert(!fstat(file, &st) && S_ISLNK(st.st_mode) && st.st_size == sizeof value - 1);
    close(file);
    assert(!fstatat(dfd, "image", &st, AT_SYMLINK_NOFOLLOW) && S_ISLNK(st.st_mode));
    assert(readlinkat(dfd, "image", out, sizeof out) == sizeof value - 1 && !strcmp(out, value));
    assert(!symlink("/bin/echo", "link"));
    assert(symlink("overwrite", "link") == -1 && errno == EEXIST);
    assert(!stat("link", &st) && S_ISREG(st.st_mode) && st.st_size == 0);
    assert(!lstat("link", &st) && S_ISLNK(st.st_mode) && (st.st_mode & 0777) == 0777 && st.st_size == 9);
    assert(readlink("link", out, 3) == 3 && !memcmp(out, "/bi", 3));
    int fd = open("link", O_PATH | O_NOFOLLOW);
    assert(fd >= 0 && !rename("link", "moved"));
    assert(!fstat(fd, &st) && S_ISLNK(st.st_mode));
    assert(readlinkat(fd, "", out, sizeof out) == 9 && !memcmp(out, "/bin/echo", 9));
    assert(!unlink("moved") && !unlink("image"));
    close(fd);
    close(dfd);
    assert(!chdir("/") && !rmdir(dir));
    puts("guest links: installer records, nofollow, directory and pinned handles OK");
}
