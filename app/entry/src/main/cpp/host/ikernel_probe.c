#define _GNU_SOURCE
#include "ikernel_probe.h"

#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

extern const unsigned char ikernel_probe_code[], ikernel_probe_code_end[];

enum { PROBE_REQUEST_OK = 73, PROBE_REQUEST_ERROR = 74, PROBE_RESULT = 42 };
enum { SECCOMP_SIGSYS_CODE = 1 };
static const uint64_t arm64_carry = UINT64_C(1) << 29;

static int report(int fd, enum ikernel_probe_stage stage, int error)
{
    struct ikernel_probe_report message = {.stage = stage, .error = error};
    return send(fd, &message, sizeof(message), MSG_NOSIGNAL) == sizeof(message) ? 0 : -1;
}

static int verify_fork(size_t page_size)
{
    volatile int *shared = mmap(NULL, page_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED) {
        return errno;
    }
    pid_t child = fork();
    int error = 0;
    if (child == 0) {
        *shared = PROBE_RESULT;
        _exit(0);
    }
    if (child < 0) {
        error = errno;
    } else {
        int status;
        pid_t waited;
        do {
            waited = waitpid(child, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (waited < 0) {
            error = errno;
        } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || *shared != PROBE_RESULT) {
            error = EPROTO;
        }
    }
    munmap((void *)shared, page_size);
    return error;
}

static void handle_guest_syscall(int signal, siginfo_t *info, void *context)
{
    if (info->si_code != SECCOMP_SIGSYS_CODE || info->si_syscall != SYS_getpid) {
        _exit(128 + signal);
    }
    ucontext_t *guest = context;
    switch (guest->uc_mcontext.regs[16]) {
        case PROBE_REQUEST_OK:
            guest->uc_mcontext.regs[0] = PROBE_RESULT;
            guest->uc_mcontext.pstate &= ~arm64_carry;
            break;
        case PROBE_REQUEST_ERROR:
            guest->uc_mcontext.regs[0] = ENOENT;
            guest->uc_mcontext.pstate |= arm64_carry;
            break;
        default:
            _exit(128 + signal);
    }
}

static int install_handler(void)
{
    struct sigaction trap = {.sa_sigaction = handle_guest_syscall, .sa_flags = SA_SIGINFO};
    sigemptyset(&trap.sa_mask);
    if (sigaction(SIGSYS, &trap, NULL) != 0) {
        return errno;
    }
    sigset_t unblock;
    sigemptyset(&unblock);
    sigaddset(&unblock, SIGSYS);
    return sigprocmask(SIG_UNBLOCK, &unblock, NULL) == 0 ? 0 : errno;
}

static int install_filter(uintptr_t code, size_t page_size)
{
    // ARM64 little-endian. Match only our fixture page and the harmless syscall.
    uint32_t page_mask = ~((uint32_t)page_size - 1u);
    struct sock_filter instructions[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getpid, 0, 6),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, instruction_pointer) + 4),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)(code >> 32), 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, instruction_pointer)),
        BPF_STMT(BPF_ALU | BPF_AND | BPF_K, page_mask),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (uint32_t)code, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog filter = {
        .len = sizeof(instructions) / sizeof(instructions[0]),
        .filter = instructions,
    };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        return errno;
    }
    long status = syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &filter);
    // TSYNC may return the TID of a thread that could not adopt the filter.
    return status > 0 ? EBUSY : (status < 0 ? errno : 0);
}

static void verify_host(int fd, void *code, size_t page_size)
{
    if (report(fd, IKERNEL_PROBE_FORK, 0) != 0) {
        return;
    }
    int error = verify_fork(page_size);
    if (error != 0) {
        report(fd, IKERNEL_PROBE_FORK, error);
        return;
    }
    if (report(fd, IKERNEL_PROBE_SIGNAL, 0) != 0) {
        return;
    }
    error = install_handler();
    if (error != 0) {
        report(fd, IKERNEL_PROBE_SIGNAL, error);
        return;
    }
    if (report(fd, IKERNEL_PROBE_SECCOMP, 0) != 0) {
        return;
    }
    pid_t host_pid = getpid();
    error = install_filter((uintptr_t)code, page_size);
    if (error != 0) {
        report(fd, IKERNEL_PROBE_SECCOMP, error);
        return;
    }
    if (report(fd, IKERNEL_PROBE_GUEST, 0) != 0) {
        return;
    }
    uint64_t (*guest)(uint64_t, uint64_t, uint64_t) = code;
    if (guest(PROBE_REQUEST_OK, SYS_getpid, 1) != PROBE_RESULT ||
        guest(PROBE_REQUEST_ERROR, SYS_getpid, 0) != ((UINT64_C(1) << 32) | ENOENT)) {
        report(fd, IKERNEL_PROBE_GUEST, EPROTO);
        return;
    }
    if (report(fd, IKERNEL_PROBE_HOST, 0) != 0) {
        return;
    }
    error = syscall(SYS_getpid) == host_pid ? 0 : EPROTO;
    report(fd, error ? IKERNEL_PROBE_HOST : IKERNEL_PROBE_DONE, error);
}

void ikernel_probe_run(int fd)
{
    if (report(fd, IKERNEL_PROBE_PAGES, 0) != 0) {
        return;
    }
    long page_size = sysconf(_SC_PAGESIZE);
    size_t code_size = (uintptr_t)ikernel_probe_code_end - (uintptr_t)ikernel_probe_code;
    if (page_size <= 0 || (page_size & (page_size - 1)) != 0 || code_size >= (size_t)page_size) {
        report(fd, IKERNEL_PROBE_PAGES, EINVAL);
        return;
    }
    void *code = mmap(NULL, (size_t)page_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED) {
        report(fd, IKERNEL_PROBE_PAGES, errno);
        return;
    }
    memcpy(code, ikernel_probe_code, code_size);
    __builtin___clear_cache(code, (char *)code + code_size);
    if (mprotect(code, (size_t)page_size, PROT_READ | PROT_EXEC) != 0) {
        report(fd, IKERNEL_PROBE_PAGES, errno);
    } else {
        verify_host(fd, code, (size_t)page_size);
    }
    munmap(code, (size_t)page_size);
}
