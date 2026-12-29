// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <termios.h>

namespace honguo::terminal {

// The Pad denies posix_openpt even before the guest starts. Keep the tty
// and its discipline in the first guest process, like iDroid's fileport
// relay. The only entry point is an inherited private socketpair. There
// is no filesystem socket, host shell or dependency on host /dev/pts.
using CreateThread = int (*)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
using SignalGroup = void (*)(int session, int group, int darwinSignal);
constexpr unsigned maxNames = 1024; // proc::kMaxPtys
bool start(int privateBase, CreateThread create, SignalGroup signalGroup);
void beforeFork();
void afterFork(bool child);
bool reserved(int fd);
bool enabled();

struct Endpoint {
    uint64_t inode = 0;
    unsigned number = 0;
    bool master = false;
    explicit operator bool() const { return inode != 0; }
};
struct Caller {
    int pid = 0;
    int session = 0;
    int group = 0;
    unsigned uid = 0;
};
enum class Action {
    Master, Slave, Controlling, Grant, Unlock, Attach, Group, Attributes,
    Window, Get, Flush, Read, Detach, Exclusive, Shared
};
struct Settings {
    termios attributes{};
    winsize window{};
    int session = 0;
    int group = 0;
    int available = 0;
};
Endpoint find(int fd);
Endpoint find(const struct stat& st);
bool present(unsigned number);
bool foreground(int session, int group);
bool device(const char* path);
bool statPath(const char* path, struct stat& st);
bool statFd(struct stat& st);
int openDevice(const char* path, int flags, Caller caller, Endpoint& opened);
// Control operations return host errno values, not Darwin values.
int control(Endpoint target, Action action, Caller caller, Settings& settings, int value = 0);
// All opens of a slave share one input queue, including canonical EOF
// records. Their sockets carry readiness tokens for select/poll/kqueue
// and the reverse stream is ordinary output, inherited by dup and fork.
bool readInput(int fd, const iovec* parts, int count, ssize_t& result,
               bool (*copy)(uint64_t, const void*, size_t));
void imported(int fd);

} // namespace honguo::terminal
