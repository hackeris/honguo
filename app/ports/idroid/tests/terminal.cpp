// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/terminal.h"
#include "ohos/terminal_line.h"

#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace tty = honguo::terminal;
using tty::Action;
using tty::Caller;
using tty::Endpoint;
using tty::Settings;

static std::atomic<unsigned> signals[32];
static constexpr Caller shell{42, 42, 42, 501};
static constexpr Caller app{22, 21, 22, 501};

static bool copyOut(uint64_t to, const void* data, size_t size)
{
    memcpy(reinterpret_cast<void*>(to), data, size);
    return true;
}
static void waitFor(int fd)
{
    pollfd p{fd, POLLIN, 0};
    assert(poll(&p, 1, 2000) == 1 && (p.revents & (POLLHUP | POLLIN)));
}
static void expect(int fd, std::string_view bytes)
{
    while (!bytes.empty()) {
        waitFor(fd);
        char buffer[256];
        ssize_t n = read(fd, buffer, std::min(sizeof buffer, bytes.size()));
        assert(n > 0 && bytes.substr(0, n) == std::string_view(buffer, n));
        bytes.remove_prefix(n);
    }
}
static void sendText(int fd, std::string_view bytes)
{
    assert(write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()));
}
static void input(int fd, std::string_view bytes, size_t limit = 100)
{
    waitFor(fd);
    char first, rest[100]{};
    iovec v[] = {{&first, 1}, {rest, limit - 1}};
    ssize_t size;
    assert(tty::readInput(fd, v, 2, size, copyOut));
    assert(size == static_cast<ssize_t>(bytes.size()));
    if (size) assert(first == bytes[0] && std::string_view(rest, size - 1) == bytes.substr(1));
}
static void awaitSignal(int sig, int count = 1)
{
    for (int i = 0; i < 300 && signals[sig].load() < static_cast<unsigned>(count); ++i) usleep(2000);
    assert(signals[sig].load() == static_cast<unsigned>(count));
}

static void discipline()
{
    tty::Discipline line;
    int sig = 0;
    auto feed = [&](std::string_view text) { line.input(text, [&](int n) { sig = n; }); };
    feed("x果\177abc\027word\025xy\r");
    assert(line.next() == "xy\n");
    assert(line.output.substr(line.output.size() - 4) == "xy\r\n");
    line.consume(1);
    assert(line.next() == "y\n");
    feed("old\003");
    assert(sig == 2 && !line.ready());
    feed("\026\003\004\004");
    assert(line.next() == "\003");
    line.consume(1);
    assert(line.ready() && line.next().empty());
    line.consume(0);
    assert(!line.ready());
    feed("\023");
    assert(line.stopped);
    feed("\021");
    assert(!line.stopped);
    feed(std::string(5000, 'm') + "\r");
    assert(line.next().size() == tty::Discipline::lineLimit);
    line.flush(3);
    feed("abc");
    auto mode = line.mode;
    cfmakeraw(&mode);
    line.set(mode, false);
    assert(line.next() == "abc");
    line.flush(3);
    feed(std::string_view("\0\r\003\004", 4));
    assert(line.next() == std::string_view("\0\r\003\004", 4) && line.output.empty());
}

static void session()
{
    Endpoint m, s, other;
    Settings settings;
    int master = tty::openDevice("/dev/ptmx", O_RDWR | O_CLOEXEC, app, m);
    assert(master >= 0 && m.master && m.number == 0 && (fcntl(master, F_GETFD) & FD_CLOEXEC));
    assert(!tty::reserved(master));
    assert(tty::openDevice("/dev/ttys000", O_RDWR, app, s) < 0 && errno == EIO);
    assert(tty::openDevice("/dev/tty", O_RDWR, app, s) < 0 && errno == ENXIO);
    assert(!tty::control(m, Action::Grant, app, settings));
    assert(!tty::control(m, Action::Unlock, app, settings));
    int slave = tty::openDevice("/dev/pts/0", O_RDWR, app, s);
    assert(slave >= 0 && s && !s.master && !fcntl(slave, F_GETFD));
    assert(tty::control(s, Action::Grant, app, settings) == ENOTTY);
    assert(tty::control(s, Action::Attach, app, settings) == EPERM);
    assert(!tty::control(s, Action::Attach, shell, settings));
    assert(settings.session == 42 && settings.group == 42);
    assert(tty::foreground(42, 42) && !tty::foreground(41, 42));
    assert(tty::control(s, Action::Group, app, settings, 99) == ENOTTY);
    assert(!tty::control(s, Action::Group, shell, settings, 99));
    assert(!tty::foreground(42, 42) && tty::foreground(42, 99));
    assert(!tty::control(m, Action::Get, app, settings) && settings.group == 99);
    struct stat st{}, path{};
    assert(tty::statPath("/dev/ttys000", path) && !fstat(slave, &st) && tty::statFd(st));
    assert(S_ISCHR(st.st_mode) && major(st.st_rdev) == 136 && st.st_ino == path.st_ino);
    int alias = tty::openDevice("/dev/tty", O_RDWR | O_NONBLOCK, shell, other);
    assert(alias >= 0 && other.number == s.number && s.inode != other.inode);
    int copy = dup(slave);
    assert(copy >= 0 && tty::find(copy).inode == s.inode);
    close(slave);
    char unused;
    iovec v{&unused, 1};
    ssize_t n;
    assert(tty::readInput(alias, &v, 1, n, copyOut) && n == -1 && errno == EAGAIN);
    sendText(master, "abcd\177\rx\004\004");
    expect(master, "abcd\b \b\r\nx");
    input(copy, "ab", 2);
    input(alias, "c\n");
    input(copy, "x");
    input(alias, "");
    assert(tty::readInput(alias, &v, 1, n, copyOut) && n == -1 && errno == EAGAIN);
    close(alias);
    for (int sig : {2, 3, 18}) {
        char control = sig == 2 ? 3 : sig == 3 ? 28 : 26;
        sendText(master, {&control, 1});
        awaitSignal(sig);
    }
    // Signals may discard unsent echo. Synchronize with a marker.
    settings.window = {36, 120, 840, 1280};
    assert(!tty::control(m, Action::Window, app, settings));
    assert(!tty::control(m, Action::Window, app, settings));
    awaitSignal(28);
    assert(!tty::control(s, Action::Get, shell, settings) && settings.window.ws_col == 120);
    cfmakeraw(&settings.attributes);
    assert(!tty::control(s, Action::Attributes, shell, settings));
    char drop[256];
    while (recv(master, drop, sizeof drop, MSG_DONTWAIT) > 0) {}
    sendText(master, std::string_view("\0\r\003", 3));
    input(copy, std::string_view("\0\r\003", 3));
    sendText(copy, "ok\n");
    expect(master, "ok\n");
    int masterCopy = dup(master);
    close(master);
    assert(tty::find(masterCopy).inode == m.inode);
    close(masterCopy);
    waitFor(copy);
    awaitSignal(1);
    assert(!tty::foreground(42, 99));
    assert(!tty::present(0));
    assert(read(copy, drop, sizeof drop) == 0);
    close(copy);
}

static void acrossFork()
{
    Endpoint m, s;
    Settings settings;
    int master = tty::openDevice("/dev/ptmx", O_RDWR, app, m);
    assert(master >= 0 && !tty::control(m, Action::Unlock, app, settings));
    int slave = tty::openDevice("/dev/ttys000", O_RDWR, app, s);
    assert(slave >= 0);
    tty::beforeFork();
    pid_t child = fork();
    tty::afterFork(child == 0);
    assert(child >= 0);
    if (!child) {
        close(master);
        assert(tty::find(slave).inode == s.inode);
        assert(!tty::control(s, Action::Attach, shell, settings));
        input(slave, "line\n");
        sendText(slave, "reply\n");
        _exit(0);
    }
    close(slave);
    sendText(master, "line\r");
    expect(master, "line\r\nreply\r\n");
    waitFor(master);
    char c;
    assert(read(master, &c, 1) == 0);
    close(master);
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
}

int main()
{
    alarm(20);
    discipline();
    assert(tty::start(180, pthread_create, [](int session, int group, int sig) {
        assert(session == 42 && group == 99);
        ++signals[sig];
    }));
    assert(!tty::device("/dev/fd/1") && !tty::device("/dev/ttys12x"));
    session();
    acrossFork();
    std::thread threads[4];
    for (auto& t : threads) {
        t = std::thread([] {
            for (int i = 0; i < 50; ++i) {
                Endpoint m, s;
                Settings cfg;
                int master = tty::openDevice("/dev/ptmx", O_RDWR, app, m);
                assert(master >= 0 && !tty::control(m, Action::Unlock, app, cfg));
                char path[32];
                snprintf(path, sizeof path, "/dev/ttys%03u", m.number);
                int slave = tty::openDevice(path, O_RDWR, app, s);
                assert(slave >= 0);
                std::string text = std::to_string(m.inode);
                sendText(master, text + "\n");
                expect(master, text + "\r\n");
                input(slave, text + "\n");
                close(slave);
                waitFor(master);
                close(master);
            }
        });
    }
    for (auto& t : threads) t.join();
    puts("Darwin PTY relay: canonical, raw, dup, fork, signals and concurrent terminals OK");
    fflush(stdout);
    _exit(0); // same lifetime as ikernel's first process and detached relay
}
