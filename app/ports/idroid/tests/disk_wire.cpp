// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/disk_wire.h"
#include <cassert>
#include <cstdlib>
#include <thread>
#include <sys/eventfd.h>

using namespace honguo::disk;

int main()
{
    char home[] = "/tmp/honguo-disk-XXXXXX";
    assert(mkdtemp(home));
    const std::string root = std::string(home) + "/root";
    assert(!mkdir(root.c_str(), 0700));
    const std::string disk = root + "/Sample.DMG";
    int src = open(disk.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(src >= 0 && write(src, "img", 3) == 3);
    close(src);
    const std::string dest = root + "/Volumes/" + prefix + std::to_string(getpid());
    const std::string path = std::string(home) + endpoint;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    assert(path.size() < sizeof addr.sun_path);
    memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    const int server = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    assert(server >= 0 && !bind(server, reinterpret_cast<sockaddr *>(&addr), sizeof addr));
    assert(!listen(server, 1));
    std::thread worker([&] {
        int fd = accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
        assert(fd >= 0);
        ucred owner{};
        assert(peer(fd, owner) && owner.pid == getpid());
        Request request;
        int image = receiveImage(fd, request);
        assert(image >= 0 && !strcmp(request.basename, "Sample.DMG"));
        assert(!unlink(disk.c_str()));
        assert(fcntl(image, F_GETFD) & FD_CLOEXEC);
        assert((fcntl(image, F_GETFL) & O_ACCMODE) == O_RDONLY);
        char data[4]{};
        assert(read(image, data, 3) == 3 && !strcmp(data, "img"));
        close(image);
        Reply reply{0, "capacity 1024 64\nvolume Example\n"};
        assert(send(fd, &reply, sizeof reply, MSG_NOSIGNAL) == sizeof reply);
        close(fd);
    });
    std::string text;
    assert(unpack(root.c_str(), disk.c_str(), "/Volumes/Other", &text) == EINVAL);
    assert(!unpack(root.c_str(), disk.c_str(), dest.c_str(), &text));
    assert(text == "capacity 1024 64\nvolume Example\n");
    worker.join();
    close(server);
    assert(!unlink(path.c_str()));
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair));
    Request invalid{};
    assert(send(pair[0], &invalid, sizeof invalid, 0) == sizeof invalid);
    assert(receiveImage(pair[1], invalid) == -EPROTO);
    // Two rights can fit in the padding reserved for one. Reject the
    // message and close both copies even on that ABI.
    int file = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(file >= 0);
    int before = dup(file);
    assert(before >= 0);
    close(before);
    int extra[2] = {file, file};
    alignas(cmsghdr) char rights[CMSG_SPACE(sizeof extra)]{};
    Request many{"sample"};
    iovec part{&many, sizeof many};
    msghdr msg{};
    msg.msg_iov = &part;
    msg.msg_iovlen = 1;
    msg.msg_control = rights;
    msg.msg_controllen = sizeof rights;
    auto *pass = CMSG_FIRSTHDR(&msg);
    pass->cmsg_type = SCM_RIGHTS;
    pass->cmsg_level = SOL_SOCKET;
    pass->cmsg_len = CMSG_LEN(sizeof extra);
    memcpy(CMSG_DATA(pass), extra, sizeof extra);
    assert(sendmsg(pair[0], &msg, 0) == sizeof many);
    assert(receiveImage(pair[1], invalid) < 0);
    int after = dup(file);
    assert(before == after);
    close(after);
    close(file);
    assert(!sendImage(pair[0], root.c_str()));
    int folder = receiveImage(pair[1], invalid);
    struct stat st{};
    assert(folder >= 0 && !fstat(folder, &st) && S_ISDIR(st.st_mode));
    close(folder);
    assert(!fcntl(pair[1], F_SETFL, O_NONBLOCK));
    char pending;
    assert(recv(pair[1], &pending, 1, MSG_PEEK) == -1 && errno == EAGAIN);
    const int done = eventfd(0, EFD_CLOEXEC);
    assert(done >= 0);
    std::thread signal([&] {
        const uint64_t finished = 1;
        assert(write(done, &finished, sizeof finished) == sizeof finished);
    });
    assert(!disconnected(pair[1], done));
    signal.join();
    uint64_t value;
    assert(read(done, &value, sizeof value) == sizeof value);
    close(pair[0]);
    assert(disconnected(pair[1], done));
    close(done);
    assert(receiveImage(pair[1], invalid) == -EPROTO);
    close(pair[1]);
    assert(!rmdir(root.c_str()) && !rmdir(home));
    puts("disk image: confined staging, read-only descriptor, sparse folder and reply OK");
}
