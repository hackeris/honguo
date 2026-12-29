// SPDX-License-Identifier: GPL-3.0-or-later
#include "aqua.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace honguo::panel;

struct Agent {
    char dir[64] = "/tmp/honguo-aqua-XXXXXX";
    std::string path;
    int listener = -1;

    Agent()
    {
        assert(mkdtemp(dir));
        path = std::string(dir) + "/.idroid-input";
        listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        memcpy(addr.sun_path, path.c_str(), path.size() + 1);
        assert(listener >= 0 && !bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof addr));
        assert(!listen(listener, 3));
    }
    ~Agent()
    {
        close(listener);
        unlink(path.c_str());
        rmdir(dir);
    }

    template<class Reply> std::thread respond(char wanted, Reply reply)
    {
        return std::thread([this, wanted, reply] {
            int fd = accept(listener, nullptr, nullptr);
            char command;
            assert(fd >= 0 && read(fd, &command, 1) == 1 && command == wanted);
            reply(fd);
            close(fd);
        });
    }
};

static void checkMenu(Agent &agent)
{
    for (int height : {0, 1, 0x1234, 65535, -1}) {
        auto peer = agent.respond('M', [height](int fd) {
            const uint8_t bytes[] = {uint8_t(height >> 8), uint8_t(height)};
            assert(write(fd, bytes, 1) == 1);
            if (height >= 0) assert(write(fd, bytes + 1, 1) == 1);
        });
        assert(Aqua(agent.path, 1000).menuHeight() == height);
        peer.join();
    }
    assert(Aqua(agent.path + ".none", 250).menuHeight() == -1);
    assert(Aqua(agent.path, 1).menuHeight() == -1);
}

static void checkSamples()
{
    int fds[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds));
    uint64_t last = 0;
    Packet touch, key;
    assert(input(touch, Trackpad, 0, 0, 0.25f, 0.05f));
    assert(input(key, Keyboard, 4, 0, 0, 0));
    constexpr uint64_t time = 0x123456789ab;
    assert(sendInput(fds[0], &touch, 1, time, last) && last == time);
    assert(sendInput(fds[0], &touch, 1, time, last));
    assert(sendInput(fds[0], &key, 1, 0, last) && !last);
    Packet events[5];
    assert(read(fds[1], events, sizeof events) == sizeof events);
    assert((events[0] == Packet{tag("IDTM"), uint32_t(time), uint32_t(time >> 32), 0, 0}));
    assert(events[1] == touch && events[2] == touch);
    assert((events[3] == Packet{tag("IDTM"), 0, 0, 0, 0}) && events[4] == key);
    close(fds[1]);
    assert(!sendInput(fds[0], &touch, 1, time, last) && !last);
    close(fds[0]);
}

int main()
{
    alarm(20);
    Agent agent;
    checkMenu(agent);
    checkSamples();
    puts("Aqua: menu bounds, hidden edge, short reply, missing agent, timeout and HID sample timing OK");
}
