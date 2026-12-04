#include "fixtures/memory_probe.h"

#include <stdbool.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void)
{
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
        perror("socketpair");
        return 1;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }
    if (pid == 0) {
        close(sockets[0]);
        const int result = memory_probe_target(sockets[1]);
        close(sockets[1]);
        _exit(result != 0);
    }

    close(sockets[1]);
    const struct memory_probe_result result = memory_probe_server(sockets[0], pid);
    close(sockets[0]);
    int target_status = 0;
    const bool target_exited = waitpid(pid, &target_status, 0) == pid && WIFEXITED(target_status) &&
        WEXITSTATUS(target_status) == 0;
    printf("stage=%s status=%d checks=%#x server=%ld target=%ld targetExited=%d\n", result.stage, result.status,
        result.checks, (long)getpid(), (long)pid, target_exited);
    return result.status != 0 || result.checks != MEMORY_PROBE_ALL || !target_exited;
}
