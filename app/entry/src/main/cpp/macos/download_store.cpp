// SPDX-License-Identifier: GPL-3.0-or-later
#include "download_store.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <new>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace honguo::downloads {
namespace {

constexpr int directory = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
constexpr int reading = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;

struct File {
    int fd;
    explicit File(int value = -1) : fd(value) {}
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    ~File() { reset(); }
    void reset(int next = -1)
    {
        if (fd >= 0) close(fd);
        fd = next;
    }
};

// A filename coming from readdir has to round-trip through ArkTS without
// substitution. Otherwise two different names could appear as one entry.
bool validName(std::string_view s)
{
    if (s.empty() || s == "." || s == ".." || s.size() > NAME_MAX) return false;
    for (size_t pos = 0; pos < s.size();) {
        const uint8_t first = s[pos++];
        if (!first || first == '/') return false;
        if (first <= 0x7f) continue;
        if (first < 0xc2 || first > 0xf4) return false;
        const size_t extra = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (extra > s.size() - pos) return false;
        const uint8_t second = s[pos];
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90)) return false;
        for (size_t i = 0; i < extra; ++i)
            if ((s[pos++] & 0xc0) != 0x80) return false;
    }
    return true;
}

int descend(File &dir, const char *name)
{
    const int child = openat(dir.fd, name, directory);
    if (child < 0) return errno;
    dir.reset(child);
    return 0;
}

int openDownloads(int files, const std::string &folder, File &dir)
{
    // Check every directory, including the part installed by fwprep.
    // An emulated symlink is a regular file and fails O_DIRECTORY too.
    dir.reset(openat(files, "macos", directory));
    if (dir.fd < 0) return errno;
    for (const char *part : {"root", "Users", "darwin", "Downloads"})
        if (int error = descend(dir, part)) return error;
    if (folder.empty()) return 0;
    if (folder.size() >= PATH_MAX) return ENAMETOOLONG;
    size_t start = 0;
    while (true) {
        const size_t end = folder.find('/', start);
        const auto name = folder.substr(start, end - start);
        if (!validName(name)) return EINVAL;
        if (int error = descend(dir, name.c_str())) return error;
        if (end == std::string::npos) return 0;
        start = end + 1;
    }
}

std::string identity(const struct stat &st)
{
    // Check again after the picker/dialog. Finder might have replaced a
    // file at this name while a user was choosing the destination.
    return std::to_string(st.st_dev) + "/" + std::to_string(st.st_ino) + "/" +
        std::to_string(st.st_ctim.tv_sec) + "/" + std::to_string(st.st_ctim.tv_nsec);
}

bool regular(const struct stat &st)
{
    return S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_size >= 0;
}

bool plainFile(int fd, const struct stat &st)
{
    if (!regular(st)) return false;
    if (st.st_size) return true;
    // See ports/idroid/ohos/links.cpp. Never export a guest symlink
    // placeholder as if it were an empty user document.
    return fgetxattr(fd, "user.idroid.symlink", nullptr, 0) < 0 && errno == ENODATA;
}

struct CloseDir {
    void operator()(DIR *dir) const { closedir(dir); }
};
using Directory = std::unique_ptr<DIR, CloseDir>;

Directory enumerate(int parent, const char *name)
{
    int fd = openat(parent, name, directory);
    if (fd < 0) return {};
    Directory d(fdopendir(fd));
    if (!d) {
        const int error = errno;
        close(fd);
        errno = error;
    }
    return d;
}

int list(int parent, Result &result)
{
    auto dir = enumerate(parent, ".");
    if (!dir) return errno;
    for (;;) {
        errno = 0;
        const auto *item = readdir(dir.get());
        if (!item) {
            if (errno) return errno;
            break;
        }
        const char *name = item->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (!validName(name)) { ++result.skipped; continue; }
        struct stat st{};
        if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW)) {
            if (errno != ENOENT) ++result.skipped;
            continue;
        }
        const bool folder = S_ISDIR(st.st_mode);
        bool transferable = regular(st);
        if (transferable && st.st_size == 0) {
            File file(openat(parent, name, reading));
            transferable = file.fd >= 0 && plainFile(file.fd, st);
        }
        result.entries.push_back({name, identity(st), folder, transferable, st.st_size,
                                  st.st_mtim.tv_sec * 1000LL + st.st_mtim.tv_nsec / 1000000});
    }
    std::sort(result.entries.begin(), result.entries.end(), [](const Entry &a, const Entry &b) {
        return a.folder != b.folder ? a.folder : a.name < b.name;
    });
    return 0;
}

int copy(int input, int output, const struct stat &source)
{
    // Fixed memory regardless of image size. Positional I/O leaves the
    // picker's offset alone even when we share its open file description.
    constexpr size_t chunk = 256 * 1024;
    std::unique_ptr<uint8_t[]> buffer(new (std::nothrow) uint8_t[chunk]);
    if (!buffer) return ENOMEM;
    off_t offset = 0;
    while (offset < source.st_size) {
        const auto request = std::min<off_t>(chunk, source.st_size - offset);
        const ssize_t n = pread(input, buffer.get(), request, offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return n ? errno : EIO;
        ssize_t done = 0;
        while (done < n) {
            const ssize_t written = pwrite(output, buffer.get() + done, n - done, offset + done);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) return written ? errno : EIO;
            done += written;
        }
        offset += n;
    }
    struct stat end{};
    if (fstat(input, &end)) return errno;
    if (end.st_size != source.st_size || end.st_mtim.tv_sec != source.st_mtim.tv_sec ||
        end.st_mtim.tv_nsec != source.st_mtim.tv_nsec) return ESTALE;
    if (fsync(output)) return errno;
    return 0;
}

// Like IosFiles.createDocument: "report.pdf", "report (2).pdf", ...
// Resolve collisions in the create operation, including races with Finder.
template<class Create>
int createUnique(const std::string &name, Result &result, Create create)
{
    const auto dot = name.find_last_of('.');
    const size_t suffix = dot == 0 || dot == std::string::npos ? name.size() : dot;
    std::string candidate = name;
    for (uint64_t n = 2;; ++n) {
        if (!create(candidate.c_str())) {
            result.name = candidate;
            return 0;
        }
        if (errno != EEXIST) return errno;
        candidate = name.substr(0, suffix) + " (" + std::to_string(n) + ")" + name.substr(suffix);
        if (candidate.size() > NAME_MAX) return ENAMETOOLONG;
    }
}

int importFile(int files, int parent, const Request &request, Result &result)
{
    struct stat st{};
    if (fstat(request.fd, &st)) return errno;
    if (!S_ISREG(st.st_mode) || st.st_size < 0) return ENOTSUP;
    // Outside the guest. An interrupted import leaves one reusable staging
    // file instead of exposing a partial document or a growing list of them.
    constexpr const char *part = ".honguo-import.part";
    File temporary(openat(files, part, O_CREAT | O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600));
    if (temporary.fd < 0) return errno;
    if (flock(temporary.fd, LOCK_EX | LOCK_NB)) return errno;
    struct stat tmp{}, path{};
    if (fstat(temporary.fd, &tmp) || fstatat(files, part, &path, AT_SYMLINK_NOFOLLOW)) return errno;
    if (!regular(tmp) || tmp.st_dev != path.st_dev || tmp.st_ino != path.st_ino ||
        (tmp.st_dev == st.st_dev && tmp.st_ino == st.st_ino)) return EINVAL;
    int error = ftruncate(temporary.fd, 0) ? errno : copy(request.fd, temporary.fd, st);
    if (!error) {
        error = createUnique(request.name, result, [&](const char *name) {
            return renameat2(files, part, parent, name, RENAME_NOREPLACE);
        });
    }
    if (error) unlinkat(files, part, 0);
    return error;
}

int exportFile(int parent, const Request &request)
{
    File input(openat(parent, request.name.c_str(), reading));
    if (input.fd < 0) return errno;
    struct stat src{}, dest{};
    if (fstat(input.fd, &src) || fstat(request.fd, &dest)) return errno;
    if (!plainFile(input.fd, src) || !regular(dest)) return ENOTSUP;
    if (identity(src) != request.identity) return ESTALE;
    if (dest.st_size || (src.st_dev == dest.st_dev && src.st_ino == dest.st_ino)) return EEXIST;
    if (int error = copy(input.fd, request.fd, src)) {
        // Only the new, empty file chosen by the save picker may be reset.
        if (ftruncate(request.fd, 0)) return errno;
        return error;
    }
    return 0;
}

// Remove a folder only after confirmation in the UI. Traverse by file
// descriptors, without following either native or emulated symlinks.
// A deep guest tree should not recurse on the N-API worker's stack.
int removeFolder(int parent, const Request &request)
{
    struct Folder {
        Directory dir;
        std::string name;
        dev_t device;
        ino_t inode;
    };
    std::vector<Folder> stack;
    auto push = [&](int at, const char *name) -> int {
        auto d = enumerate(at, name);
        if (!d) return errno;
        struct stat st{};
        if (fstat(dirfd(d.get()), &st)) return errno;
        if (stack.empty() && identity(st) != request.identity) return ESTALE;
        if (!stack.empty() && st.st_dev != stack.front().device) return EXDEV;
        stack.push_back({std::move(d), name, st.st_dev, st.st_ino});
        return 0;
    };
    if (int error = push(parent, request.name.c_str())) return error;
    while (!stack.empty()) {
        auto &current = stack.back();
        const int fd = dirfd(current.dir.get());
        errno = 0;
        const auto *item = readdir(current.dir.get());
        if (!item) {
            if (errno) return errno;
            const int at = stack.size() == 1 ? parent : dirfd(stack[stack.size() - 2].dir.get());
            struct stat st{};
            if (fstatat(at, current.name.c_str(), &st, AT_SYMLINK_NOFOLLOW)) return errno;
            if (current.device != st.st_dev || current.inode != st.st_ino) return ESTALE;
            if (unlinkat(at, current.name.c_str(), AT_REMOVEDIR)) return errno;
            stack.pop_back();
            continue;
        }
        const char *name = item->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        struct stat st{};
        if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW)) {
            if (errno == ENOENT) continue;
            return errno;
        }
        if (S_ISDIR(st.st_mode)) {
            if (int error = push(fd, name)) return error;
        } else if (unlinkat(fd, name, 0) && errno != ENOENT) {
            return errno;
        }
    }
    return 0;
}

} // namespace

int perform(const std::string &filesDir, const Request &request, Result &result)
{
    result = {};
    if (filesDir.empty() || filesDir.front() != '/' || filesDir.find('\0') != std::string::npos)
        return EINVAL;
    File files(open(filesDir.c_str(), directory));
    if (files.fd < 0) return errno;
    File parent;
    if (int error = openDownloads(files.fd, request.folder, parent)) return error;
    if (request.action == Action::List) return list(parent.fd, result);
    if (!validName(request.name)) return EINVAL;
    if (request.action == Action::MakeFolder)
        return createUnique(request.name, result, [&](const char *name) { return mkdirat(parent.fd, name, 0700); });
    if (request.action == Action::Import) return importFile(files.fd, parent.fd, request, result);
    struct stat st{};
    if (fstatat(parent.fd, request.name.c_str(), &st, AT_SYMLINK_NOFOLLOW)) return errno;
    if (identity(st) != request.identity) return ESTALE;
    switch (request.action) {
    case Action::Export:
        if (!regular(st)) return ENOTSUP;
        return exportFile(parent.fd, request);
    case Action::Rename:
        if (!validName(request.newName)) return EINVAL;
        if (renameat2(parent.fd, request.name.c_str(), parent.fd, request.newName.c_str(), RENAME_NOREPLACE))
            return errno;
        result.name = request.newName;
        return 0;
    case Action::Remove:
        if (S_ISDIR(st.st_mode)) return removeFolder(parent.fd, request);
        return unlinkat(parent.fd, request.name.c_str(), 0) ? errno : 0;
    default:
        return EINVAL;
    }
}

} // namespace honguo::downloads
