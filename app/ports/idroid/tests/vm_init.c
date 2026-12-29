// PID 1 in a disposable ARM64 QEMU guest. Runs the actual OHOS-linked CLI.
#define _GNU_SOURCE
#include "fixtures/ikernel_root.h"
#include "host/ikernel_probe.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static void require(int ok, const char *stage)
{
    if (ok) return;
    perror(stage);
    puts("HONGUO_VM=FAIL");
    reboot(RB_POWER_OFF);
    _exit(1);
}

static void mount_fs(const char *kind, const char *path)
{
    require(mkdir(path, 0755) == 0 || errno == EEXIST, path);
    require(mount(kind, path, kind, 0, NULL) == 0, kind);
}

static void mount_disk(void)
{
    int fd = open("/virtio_blk.ko", O_RDONLY);
    if (fd >= 0) {
        require(syscall(SYS_finit_module, fd, "", 0) == 0, "virtio_blk");
        close(fd);
    }
    require(mkdir("/mac", 0700) == 0, "mountpoint");
    for (int i = 0; i < 100 && access("/dev/vda", F_OK) != 0; ++i) usleep(50000);
    require(mount("/dev/vda", "/mac", "ext4", 0, NULL) == 0, "macOS test disk");
}

static void check_host(void)
{
    int fds[2];
    require(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fds) == 0, "probe socketpair");
    pid_t pid = fork();
    require(pid >= 0, "probe fork");
    if (pid == 0) {
        close(fds[0]);
        ikernel_probe_run(fds[1]);
        _exit(0);
    }
    close(fds[1]);
    for (int next = 0; next <= IKERNEL_PROBE_DONE; ++next) {
        struct ikernel_probe_report report;
        require(recv(fds[0], &report, sizeof report, MSG_TRUNC) == sizeof report, "probe size");
        errno = report.error;
        require(report.stage == next && !report.error, "probe stage");
    }
    close(fds[0]);
    int status;
    require(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0, "probe exit");
    puts("IKERNEL_LINUX_PROBE=PASS");
}

int main(void)
{
    setbuf(stdout, NULL);
    mount_fs("proc", "/proc");
    mount_fs("sysfs", "/sys");
    mount_fs("devtmpfs", "/dev");
    require(mkdir("/tmp", 0700) == 0, "scratch");
    char *args[80] = {"/ikernel", "--root", "/mac/root", "--panel-port", "0", "--log", "load,missing"};
    int n = 7;
    int spec = open("/guest-args", O_RDONLY);
    int fixture = spec == -1;
    char command[4096];
    if (fixture) {
        check_host();
        require(mkdir("/mac", 0700) == 0 && mkdir("/mac/root", 0700) == 0, "fixture root");
        errno = honguo_make_test_root("/mac/root");
        require(errno == 0, "test files");
        args[n++] = "--scratch";
        args[n++] = "/tmp";
        args[n++] = HONGUO_GUEST_PROGRAM;
        args[n++] = HONGUO_GUEST_ARGUMENT;
    } else {
        ssize_t length = read(spec, command, sizeof command);
        close(spec);
        require(length > 0 && command[length - 1] == 0, "guest arguments");
        mount_disk();
        for (char *p = command; p < command + length; p += strlen(p) + 1) {
            require(n < (int)(sizeof args / sizeof *args) - 1, "too many arguments");
            args[n++] = p;
        }
    }
    int output[2];
    require(pipe2(output, O_CLOEXEC) == 0, "pipe");
    pid_t pid = fork();
    require(pid >= 0, "fork");
    if (pid == 0) {
        if (fixture && dup2(output[1], STDOUT_FILENO) < 0) _exit(126);
        execv(args[0], args);
        perror("exec ikernel");
        _exit(127);
    }
    close(output[1]);
    char actual[128] = {};
    size_t total = 0;
    if (fixture) {
        while (total < sizeof actual - 1) {
            ssize_t len = read(output[0], actual + total, sizeof actual - 1 - total);
            if (len < 0 && errno == EINTR) continue;
            if (len <= 0) break;
            total += (size_t)len;
        }
    }
    close(output[0]);
    pid_t panel = -1;
    if (access("/panel", X_OK) == 0) {
        panel = fork();
        require(panel >= 0, "fork panel");
        if (!panel) {
            execl("/panel", "/panel", NULL);
            _exit(127);
        }
    }
    int status;
    struct rusage usage = {};
    while (1) {
        pid_t ended = wait4(-1, &status, 0, &usage);
        if (ended == pid) break;
        if (panel > 0 && ended == panel) {
            int received = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            printf("panel status=%d peakRssKiB=%ld\n", status, usage.ru_maxrss);
            puts(received ? "HONGUO_VM=PASS" : "HONGUO_VM=FAIL");
            reboot(RB_POWER_OFF);
            return !received;
        }
        require(ended > 0 || errno == EINTR, "waitpid");
    }
    if (fixture) printf("guest stdout=[%s]\n", actual);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
    printf("guest exit=%d peakRssKiB=%ld\n", code, usage.ru_maxrss);
    int ok = fixture ? (code == HONGUO_GUEST_EXIT && total == sizeof HONGUO_GUEST_ARGUMENT - 1 &&
        !memcmp(actual, HONGUO_GUEST_ARGUMENT, total)) : (panel < 0 && code == 0);
    puts(ok ? "HONGUO_VM=PASS" : "HONGUO_VM=FAIL");
    reboot(RB_POWER_OFF);
    return !ok;
}
