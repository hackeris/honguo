// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/socket_flags.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

namespace sf = honguo::socket_flags;

// Reproduce the Pad's F_SETFL result independently of the build host.
// The inherited descriptor, SO_COOKIE and control messages are real.
static int set(int fd, int flags)
{
    if (flags & O_NOATIME) {
        errno = EINVAL;
        return -1;
    }
    return fcntl(fd, F_SETFL, flags);
}

static int change(int fd, bool on)
{
    const int flags = fcntl(fd, F_GETFL);
    assert(flags >= 0);
    return sf::update(fd, on ? flags | O_NOATIME : flags & ~O_NOATIME, set);
}

static bool suppressed(int fd)
{
    return sf::suppressed(fd, fcntl(fd, F_GETFL));
}

static void transfer(int fd, int channel, bool send)
{
    char byte = 'x';
    iovec vec{&byte, 1};
    alignas(cmsghdr) unsigned char control[CMSG_SPACE(sizeof(int))]{};
    msghdr msg{};
    msg.msg_iov = &vec;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    auto* c = CMSG_FIRSTHDR(&msg);
    if (send) {
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        __builtin_memcpy(CMSG_DATA(c), &fd, sizeof(fd));
        assert(sendmsg(channel, &msg, 0) == 1);
    } else {
        assert(recvmsg(channel, &msg, 0) == 1);
        assert(c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS);
        assert(c->cmsg_len == CMSG_LEN(sizeof(int)));
        int copy = -1;
        __builtin_memcpy(&copy, CMSG_DATA(c), sizeof(copy));
        assert(copy >= 0 && suppressed(copy));
        assert(change(copy, false) == 0 && !suppressed(copy));
        close(copy);
    }
}

static void verifySocket(int type)
{
    int fds[2], channel[2];
    assert(!socketpair(AF_UNIX, type | SOCK_NONBLOCK, 0, fds));
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, channel));
    int old = fds[0], alias = dup(old);
    assert(alias >= 0 && !suppressed(alias));
    assert(change(old, true) == 0);
    assert(suppressed(old) && suppressed(alias) && !suppressed(fds[1]));
    assert(fcntl(alias, F_GETFL) & O_NONBLOCK);
    assert(!fcntl(alias, F_SETFL, 0) && suppressed(old));

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        assert(suppressed(old));
        close(old);
        close(alias);
        close(channel[0]);
        transfer(-1, channel[1], false);
        _exit(0);
    }
    transfer(alias, channel[0], true);
    int status = -1;
    assert(waitpid(child, &status, 0) == child && status == 0);
    assert(!suppressed(alias) && !suppressed(old));
    uint64_t id;
    assert(sf::cookie(old, id) && !sf::lookup(alias, sf::closed));
    sf::closed->assign(id, true);
    assert(sf::lookup(alias, sf::closed) && !suppressed(old));
    assert(change(alias, true) == 0);
    assert(dup2(fds[1], old) == old);
    assert(!suppressed(old) && suppressed(alias));
    assert(!sf::lookup(old, sf::closed) && sf::lookup(alias, sf::closed));
    for (int fd : {old, alias, fds[1], channel[0], channel[1]}) close(fd);
}

int main(int argc, char** argv)
{
    constexpr size_t capacity = 65536;
    void* base = mmap(nullptr, capacity, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(base != MAP_FAILED);
    static auto* ptr = static_cast<unsigned char*>(base);
    static const auto* end = ptr + capacity;
    sf::init([](size_t n) -> void* {
        auto* p = ptr;
        ptr += n;
        assert(ptr <= end);
        return p;
    });
    assert(!sf::suppressed(-1, -1) && sf::suppressed(-1, O_NOATIME));
    auto index = uint64_t{1} << 55;
    const auto step = sf::Flags::groups * sf::Flags::bits;
    for (auto v : {index, index + 1, index + 63, index + 64, index + step})
        sf::shared->assign(v, true);
    sf::shared->assign(index, false);
    assert(!sf::shared->test(index) && !sf::shared->test(index + 2));
    for (auto v : {index + 1, index + 63, index + 64, index + step}) assert(sf::shared->test(v));

    int probe = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(probe >= 0);
    uint64_t id;
    if (!sf::cookie(probe, id)) {
        // Some qemu-user builds don't translate the 64-bit socket cookie.
        // In that environment we can check rejection, never a successful
        // emulation. The native run in check-abi.sh requires real cookies.
        assert(argc == 2 && !std::strcmp(argv[1], "--allow-missing-cookie"));
        assert(change(probe, true) == -1 && errno == EINVAL);
        assert(!suppressed(probe));
        close(probe);
        assert(munmap(base, capacity) == 0);
        std::puts("socket_flags: SO_COOKIE unavailable, rejection path only");
        return 0;
    }
    close(probe);
    verifySocket(SOCK_DGRAM);
    verifySocket(SOCK_STREAM);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(fd >= 0 && change(fd, true) == -1 && errno == EINVAL);
    assert(!suppressed(fd));
    close(fd);
    fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(fd >= 0);
    assert(sf::update(fd, O_NOATIME, [](int, int) { errno = EIO; return -1; }) == -1 && errno == EIO);
    assert(!suppressed(fd));
    assert(sf::update(fd, O_NOATIME, [](int, int f) {
        errno = f & O_NOATIME ? EINVAL : EACCES;
        return -1;
    }) == -1 && errno == EACCES);
    assert(!suppressed(fd));
    close(fd);
    errno = ERANGE;
    assert(!sf::suppressed(fd, 0) && errno == ERANGE);
    assert(munmap(base, capacity) == 0);
    std::puts("socket_flags: cookie, flags, aliases, fork, SCM_RIGHTS, reuse and failure paths OK");
}
