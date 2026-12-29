// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Included by ikernel/bsd.cpp. Keep the syscall hooks small and reuse
// iDroid's guest credential, group, termios and copyin/copyout rules.
#include "terminal.h"
#include "darwin.h"
#include "proc.h"
#include "trap.h"

#include <cerrno>
#include <cstdio>

namespace idroid::trap::pty {
using namespace honguo::terminal;
namespace d = idroid::darwin;

inline Caller caller()
{
    return {proc::self_pid(), static_cast<int>(proc::getsid(0).v0),
            static_cast<int>(proc::getpgid(0).v0), proc::cred().euid};
}

inline int open(const char* path, int flags)
{
    Endpoint end;
    int fd = openDevice(path, flags, caller(), end);
    if (fd >= 0 && end.master) proc::forget_pty_owner(end.number);
    return fd;
}

inline Sys result(int error)
{
    return error ? Sys::fail(d::err(error)) : Sys::ok();
}

template<typename T>
inline Sys writeValue(uint64_t address, const T& value)
{
    return copy_out(address, &value, sizeof value) ? Sys::ok() : Sys::fail(d::EFAULT_);
}

inline bool ioctl(int fd, uint32_t req, uint64_t arg, Sys& out)
{
    if (((req >> 8) & 0xff) != 't' && req != 0x4004667fu) return false;
    auto end = find(fd);
    if (!end) return false;
    Settings cfg;
    auto handle = [&]() -> Sys {
        switch (req) {
            case 0x20007454u: { // TIOCPTYGRANT
                auto who = caller();
                who.uid = proc::cred().ruid;
                int err = control(end, Action::Grant, who, cfg);
                if (!err) proc::set_pty_owner(end.number, who.uid);
                return result(err);
            }
            case 0x20007452u: return result(control(end, Action::Unlock, {}, cfg));
            case 0x40807453u: { // TIOCPTYGNAME
                char path[128]{};
                snprintf(path, sizeof path, "/dev/ttys%03u", end.number);
                return writeValue(arg, path);
            }
            case 0x20007461u: return result(control(end, Action::Attach, caller(), cfg)); // TIOCSCTTY
            case 0x20007471u: return result(control(end, Action::Detach, caller(), cfg)); // TIOCNOTTY
            case 0x2000740du: return result(control(end, Action::Exclusive, {}, cfg));
            case 0x2000740eu: return result(control(end, Action::Shared, {}, cfg));
            case 0x80047410u: { // TIOCFLUSH
                int which;
                if (!copy_in(&which, arg, sizeof which)) return Sys::fail(d::EFAULT_);
                return result(control(end, Action::Flush, {}, cfg, which));
            }
            case 0x40087468u: // TIOCGWINSZ
                if (int e = control(end, Action::Get, {}, cfg)) return result(e);
                return writeValue(arg, cfg.window);
            case 0x80087467u: // TIOCSWINSZ
                if (!copy_in(&cfg.window, arg, sizeof cfg.window)) return Sys::fail(d::EFAULT_);
                return result(control(end, Action::Window, {}, cfg));
            case 0x40047477u: // TIOCGPGRP
                if (int e = control(end, Action::Get, {}, cfg)) return result(e);
                if (!end.master && (!cfg.session || cfg.session != caller().session)) return Sys::fail(d::ENOTTY_);
                return writeValue(arg, cfg.group);
            case 0x80047476u: { // TIOCSPGRP
                int group;
                if (!copy_in(&group, arg, sizeof group)) return Sys::fail(d::EFAULT_);
                if (group <= 0) return Sys::fail(d::EINVAL_);
                auto who = caller();
                if (!proc::terminal_group(who.session, group)) return Sys::fail(d::EPERM_);
                return result(control(end, Action::Group, who, cfg, group));
            }
            case 0x4004667fu: // FIONREAD on slave sockets must count bytes, not tokens.
                if (int e = control(end, Action::Get, {}, cfg)) return result(e);
                return writeValue(arg, cfg.available);
            default: return Sys::fail(d::ENOTTY_);
        }
    };
    if (req == 0x4004667fu && end.master) return false;
    out = handle();
    return true;
}

} // namespace idroid::trap::pty
