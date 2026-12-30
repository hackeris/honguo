// SPDX-License-Identifier: GPL-3.0-or-later
#include "download_store.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace honguo::downloads;

static std::string readFile(const fs::path &path)
{
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

int main()
{
    char dir[] = "/tmp/honguo-downloads-XXXXXX";
    assert(mkdtemp(dir));
    const fs::path files(dir), user = files / "macos/root/Users/darwin";
    const auto downloads = user / "Downloads";
    Result result;
    Request operation;
    auto execute = [&](int expected = 0) { assert(perform(dir, operation, result) == expected); };
    auto lookup = [&](const std::string &name, const std::string &folder = "") {
        Request request;
        request.folder = folder;
        Result list;
        assert(perform(dir, request, list) == 0);
        auto it = std::find_if(list.entries.begin(), list.entries.end(),
                               [&](const Entry &entry) { return entry.name == name; });
        assert(it != list.entries.end());
        return *it;
    };

    execute(ENOENT);
    fs::create_directories(downloads);
    execute();
    assert(result.entries.empty());
    std::string data(660003, 'z');
    data[0] = 0;
    data[262144] = 'X';
    data.back() = '\n';
    const auto input = files / "source", output = files / "target";
    std::ofstream(input) << data;
    const int src = open(input.c_str(), O_RDONLY | O_CLOEXEC);
    const int dst = open(output.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(src >= 0 && dst >= 0);
    assert(lseek(src, 79, SEEK_SET) == 79);
    const std::string first = "果子 🍐.rtf", second = "果子 🍐 (2).rtf";
    operation.action = Action::Import;
    operation.name = first;
    const int unreadable = open(input.c_str(), O_WRONLY | O_CLOEXEC);
    assert(unreadable >= 0);
    operation.fd = unreadable;
    execute(EBADF);
    close(unreadable);
    assert(!fs::exists(downloads / first) && !fs::exists(files / ".honguo-import.part"));
    operation.fd = src;
    std::ofstream(files / ".honguo-import.part") << "unfinished";
    execute();
    assert(result.name == first);
    execute();
    assert(result.name == second && readFile(downloads / first) == data);
    assert(lseek(src, 0, SEEK_CUR) == 79);
    assert(!fs::exists(files / ".honguo-import.part"));
    const auto entry = lookup(second);
    assert(!entry.folder && entry.transferable && entry.size == int64_t(data.size()));
    operation.action = Action::Export;
    operation.name = second;
    operation.identity = entry.identity;
    operation.fd = dst;
    execute();
    execute(EEXIST);
    assert(readFile(output) == data);
    assert(!ftruncate(dst, 0));
    operation.action = Action::Rename;
    operation.newName = first;
    execute(EEXIST);
    operation.newName = "new name";
    execute();
    assert(readFile(downloads / "new name") == data);
    std::ofstream(downloads / second) << "replacement";
    operation.action = Action::Export;
    execute(ESTALE);
    assert(readFile(output).empty());
    operation.action = Action::Remove;
    execute(ESTALE);
    assert(readFile(downloads / second) == "replacement");
    operation.identity = lookup(second).identity;
    execute();
    assert(!fs::exists(downloads / second));

    operation.action = Action::MakeFolder;
    operation.name = ".notes";
    execute();
    execute();
    assert(result.name == ".notes (2)");
    for (const auto &name : std::vector<std::string>{
             "", ".", "..", "a/b", "/root", "../other", std::string("a\0b", 3), std::string(256, 'x'),
             "\xc0\x80", "\xed\xa0\x80", "\xe0\x82\x80", "\xe2\x82", "\xf4\x90\x80\x80", "\xff"}) {
        operation.name = name;
        execute(EINVAL);
    }
    operation.name = "document";
    for (const auto *name : {"../", "/etc", ".", ".notes/..", ".notes//child", ".notes/"}) {
        operation.folder = name;
        execute(EINVAL);
    }
    operation = {};
    fs::create_directory_symlink(files, downloads / "outside");
    operation.folder = "outside";
    execute(ENOTDIR);
    operation.folder = "";
    fs::create_symlink(input, downloads / "alias");
    fs::create_hard_link(input, downloads / "hardlink");
    assert(!mkfifo((downloads / "pipe").c_str(), 0600));
    std::ofstream(downloads / "empty").close();
    assert(lookup("empty").transferable);
    const auto link = downloads / "emulated";
    std::ofstream(link).close();
    assert(!setxattr(link.c_str(), "user.idroid.symlink", "../other", 8, 0));
    for (const auto *name : {"alias", "hardlink", "pipe", "emulated"}) {
        const auto item = lookup(name);
        assert(!item.transferable && !item.folder);
        operation.action = Action::Export;
        operation.name = name;
        operation.identity = item.identity;
        operation.fd = dst;
        execute(ENOTSUP);
        assert(readFile(output).empty());
    }
    operation.action = Action::Import;
    operation.name = "alias";
    operation.fd = src;
    execute();
    assert(result.name == "alias (2)" && fs::is_symlink(downloads / "alias"));
    operation.folder = ".notes";
    execute();
    assert(result.name == "alias" && readFile(downloads / ".notes/alias") == data);
    fs::create_directories(downloads / ".notes/a/b");
    fs::create_directory_symlink(files, downloads / ".notes/a/b/out");
    std::ofstream(downloads / ".notes/a/b/.hidden") << "tmp";
    operation.action = Action::Remove;
    operation.folder = "";
    operation.name = ".notes";
    operation.identity = lookup(".notes").identity;
    execute();
    assert(!fs::exists(downloads / ".notes") && readFile(input) == data);
    operation = {};
    std::ofstream(downloads / "bad\xff").close();
    execute();
    assert(result.skipped == 1 && result.entries.front().folder);
    for (const auto &path : {downloads, user, user.parent_path(), files / "macos/root", files / "macos"}) {
        auto moved = path.string() + ".real";
        fs::rename(path, moved);
        fs::create_directory_symlink(moved, path);
        execute(ENOTDIR);
        fs::remove(path);
        fs::rename(moved, path);
    }
    close(src);
    close(dst);
    fs::remove_all(files);
    puts("Downloads: file round trip, stale selection, name collisions, links and nested folders OK");
}
