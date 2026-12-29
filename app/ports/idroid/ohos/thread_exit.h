// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <unistd.h>

namespace honguo::thread_exit {

// A Darwin thread can exit directly from a signal handler or the fast
// syscall path. Both use ikernel's alternate stack. The HarmonyOS pthread
// cleanup first disables and unmaps its signal stack. Doing that while
// still on the stack fails with EPERM and can unmap unrelated live memory.
// Always let libc finish on the original pthread stack. Only ikernel owns
// (and reuses) the alternate stack that was installed by thread_prepare.
inline thread_local jmp_buf *host = nullptr;

inline void detach()
{
    stack_t off{};
    off.ss_flags = SS_DISABLE;
    if (sigaltstack(&off, nullptr)) _exit(127);
}

// Use a trivial frame so returning here does not depend on any guest state.
// The signal mask remains blocked through pthread teardown.
inline void *run(void *(*body)(void *), void *arg)
{
    jmp_buf frame;
    host = &frame;
    if (setjmp(frame) == 0) {
        void *result = body(arg);
        host = nullptr;
        return result;
    }
    host = nullptr;
    detach();
    return nullptr;
}

[[noreturn]] inline void finish()
{
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, nullptr);
    if (host) longjmp(*host, 1);
    detach();
    pthread_exit(nullptr);
}

} // namespace honguo::thread_exit
