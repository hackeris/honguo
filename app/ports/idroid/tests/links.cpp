// SPDX-License-Identifier: GPL-3.0-or-later
#include "darwin.h"
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace idroid::path {
static const char *base;
const char *root() { return base; }
size_t root_len() { return strlen(base); }
} // namespace idroid::path

static void checkApplications(const char *dir)
{
    namespace d = idroid::darwin;
    idroid::path::base = dir;
    d::g_macos_ssv = true;
    for (const char *path : {"System", "System/Applications", "System/Applications/Utilities",
                             "Applications", "Applications/Utilities"})
        assert(!mkdir(path, 0755));
    for (const auto &prefix : {std::string("Applications/"), std::string("Applications/Utilities/")}) {
        const std::string name = prefix + "Example.app";
        const std::string bundled = "System/" + name;
        const std::string path = std::string(dir) + "/" + name;
        const std::string target = (prefix == "Applications/" ? "../" : "../../") + bundled;
        assert(!symlink(target.c_str(), path.c_str()));
        assert(!d::get_guest_flags(path.c_str(), -1, false)); // dangling
        assert(!mkdir(bundled.c_str(), 0755));
        assert(d::get_guest_flags(path.c_str(), -1, false) == 0x8000);
        const int fd = open(path.c_str(), O_PATH | O_NOFOLLOW);
        assert(fd >= 0 && d::get_guest_flags(nullptr, fd) == 0x8000);
        const uint32_t custom = 1;
        assert(!lsetxattr(path.c_str(), "user.idroid.flags", &custom, sizeof custom, XATTR_CREATE));
        assert(d::get_guest_flags(path.c_str(), -1, false) == custom);
        assert(d::get_guest_flags(nullptr, fd) == custom);
        assert(!unlink(path.c_str()));
        assert(!symlink("/Applications/Other.app", path.c_str()));
        assert(d::get_guest_flags(nullptr, fd) == custom);
        close(fd);
        assert(!d::get_guest_flags(path.c_str(), -1, false));
        assert(!unlink(path.c_str()));
        assert(!mkdir(path.c_str(), 0755));
        assert(!d::get_guest_flags(path.c_str(), -1, false));
        assert(!rmdir(path.c_str()));
        // A different name (a user's shortcut) and a nonempty file with
        // unrelated leftover metadata are never installer records.
        auto alias = path.substr(0, path.size() - 4) + " Alias.app";
        assert(!symlink(target.c_str(), alias.c_str()));
        assert(!d::get_guest_flags(alias.c_str(), -1, false) && !unlink(alias.c_str()));
        const int file = open(path.c_str(), O_CREAT | O_RDWR | O_EXCL, 0600);
        assert(file >= 0 && write(file, "x", 1) == 1);
        assert(!fsetxattr(file, "user.idroid.symlink", target.c_str(), target.size(), XATTR_CREATE));
        assert(!d::get_guest_flags(nullptr, file));
        close(file);
        assert(!unlink(path.c_str()) && !rmdir(bundled.c_str()));
    }
    for (const char *path : {"Applications/Utilities", "Applications", "System/Applications/Utilities",
                             "System/Applications", "System"}) assert(!rmdir(path));
    d::g_macos_ssv = false;
}

int main()
{
    char pattern[] = "/tmp/honguo-link-XXXXXX";
    char *dir = mkdtemp(pattern);
    assert(dir && !chdir(dir));
    checkApplications(dir);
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
    puts("guest links: bundled application flags, installer records, nofollow, directory and pinned handles OK");
}
