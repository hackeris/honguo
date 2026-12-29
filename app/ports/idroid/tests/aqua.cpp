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

static void sendFrame(int fd, int length, const std::string &data = {})
{
    const uint8_t size[] = {uint8_t(length >> 8), uint8_t(length)};
    assert(write(fd, size, 1) == 1 && write(fd, size + 1, 1) == 1);
    for (size_t i = 0; i < data.size();) {
        ssize_t n = write(fd, data.data() + i, std::min(data.size() - i, size_t(997)));
        assert(n > 0);
        i += n;
    }
}

static void checkClipboard()
{
    Agent agent;
    auto push = [&](const std::u16string &text, const std::string &wire, int ack, int expected) {
        auto peer = agent.respond('P', [&](int fd) {
            uint8_t size[2];
            assert(recv(fd, size, 2, MSG_WAITALL) == 2 && size[0] * 256u + size[1] == wire.size());
            std::string body(wire.size(), ' ');
            assert(recv(fd, body.data(), body.size(), MSG_WAITALL) == ssize_t(wire.size()) && body == wire);
            sendFrame(fd, ack);
        });
        assert(Aqua(agent.path, 1000).putText(text) == expected);
        peer.join();
    };
    auto pull = [&](int length, const std::string &wire, int expected, const std::u16string &text = u"original") {
        auto peer = agent.respond('G', [&](int fd) { sendFrame(fd, length, wire); });
        std::u16string out = u"original";
        assert(Aqua(agent.path, 1000).getText(out) == expected && out == text);
        peer.join();
    };
    const std::u16string text(u"\ufeff果\0子🍊\n", 7);
    const std::string wire("\xef\xbb\xbf果\0子🍊\n", 15);
    push(text, wire, wire.size(), 1);
    pull(wire.size(), wire, 1, text);
    push(u"ack", "ack", 2, 0);
    push(u"ack", "ack", 0, 0);
    push(u"ack", "ack", 65535, -1);
    const auto maxText = std::u16string(65534, u'a');
    const auto maxWire = std::string(65534, 'a');
    push(maxText, maxWire, 65534, 1);
    pull(65534, maxWire, 1, maxText);
    pull(65535, "", -1);
    pull(0, "", 0);
    pull(5, "abc", Aqua::noAgent);
    for (std::string bad : {"\xc0\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe4\xb8"})
        pull(bad.size(), bad, 0);
    assert(Aqua("", 1).putText(maxText + u"x") == -1);
    assert(Aqua("", 1).putText(std::u16string(21845, u'果')) == -1);
    for (const auto &bad : {std::u16string(), std::u16string(1, 0xd800), std::u16string(1, 0xdfff)}) {
        Aqua client(agent.path, 1000);
        assert(!client.putText(bad));
        int fd = accept(agent.listener, nullptr, nullptr);
        uint8_t command;
        assert(fd >= 0 && recv(fd, &command, 1, MSG_DONTWAIT) == -1 && errno == EAGAIN);
        close(fd);
    }
    std::u16string keep = u"keep";
    assert(Aqua(agent.path, 2).getText(keep) == Aqua::noAgent && keep == u"keep");
    assert(Aqua(agent.path + ".none", 20).getText(keep) == Aqua::noAgent && keep == u"keep");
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
    checkClipboard();
    checkSamples();
    puts("Aqua: menu bounds, UTF clipboard frames, short replies, timeouts and HID sample timing OK");
}
