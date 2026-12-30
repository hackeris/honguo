// SPDX-License-Identifier: GPL-3.0-or-later
// macOS arm64 guest probe. Only libSystem is needed at runtime.
typedef unsigned int socklen_t;
typedef unsigned long size_t;
typedef long ssize_t;
typedef void (*Handler)(int);
enum { AF_UNIX = 1, AF_INET = 2, SOCK_STREAM = 1, SOCK_DGRAM = 2, SOL_SOCKET = 0xffff,
       SO_NOSIGPIPE = 0x1022, F_GETFL = 3, F_SETFL = 4, F_SETNOSIGPIPE = 73, F_GETNOSIGPIPE = 74,
       O_NONBLOCK = 4, SHUT_RD = 0, SHUT_WR = 1, SHUT_RDWR = 2, MSG_NOSIGNAL = 0x80000, SIGPIPE = 13, EPIPE = 32 };
extern int socket(int, int, int);
extern int socketpair(int, int, int, int*);
extern int connect(int, const void*, socklen_t);
extern int bind(int, const void*, socklen_t);
extern int listen(int, int);
extern int accept(int, void*, socklen_t*);
extern char* mkdtemp(char*);
extern int snprintf(char*, size_t, const char*, ...);
extern int unlink(const char*);
extern int rmdir(const char*);
extern int close(int);
extern int dup(int);
extern int dup2(int, int);
extern int fcntl(int, int, ...);
extern int getsockopt(int, int, int, void*, socklen_t*);
extern int setsockopt(int, int, int, const void*, socklen_t);
extern int shutdown(int, int);
extern Handler signal(int, Handler);
extern ssize_t send(int, const void*, size_t, int);
struct vec { const void* data; size_t size; };
struct message {
    const void* name;
    socklen_t name_len;
    const struct vec* iov;
    int count;
    const void* control;
    socklen_t control_len;
    int flags;
};
extern ssize_t write(int, const void*, size_t);
extern ssize_t writev(int, const struct vec*, int);
extern ssize_t sendmsg(int, const struct message*, int);
extern int* __error(void);
extern int printf(const char*, ...);
extern int fork(void);
extern int waitpid(int, int*, int);
extern void _exit(int) __attribute__((noreturn));

#define CHECK(e) do { if (!(e)) { printf("failed at %d: %s (errno %d)\n", __LINE__, #e, *__error()); return 1; } } while (0)

static int option(int fd)
{
    int n = -1;
    socklen_t size = sizeof(n);
    if (getsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &n, &size)) return -1;
    if (size != sizeof(n)) return -2;
    return n;
}

static int nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && (flags & O_NONBLOCK);
}

static int check_pair(int type)
{
    int pair[2], on = 1;
    CHECK(!socketpair(AF_UNIX, type, 0, pair));
    int fd = pair[0], alias = dup(fd);
    CHECK(alias >= 0);
    CHECK(option(fd) == 0);
    CHECK(!setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)));
    CHECK(fcntl(alias, F_GETNOSIGPIPE) == 1 && option(pair[1]) == 0);
    CHECK(!fcntl(alias, F_SETFL, O_NONBLOCK) && option(fd) == 1);
    CHECK(nonblocking(fd));
    int child = fork();
    CHECK(child >= 0);
    if (!child) {
        if (option(alias) != 1 || fcntl(alias, F_SETNOSIGPIPE, 0)) _exit(1);
        _exit(0);
    }
    int status = -1;
    CHECK(waitpid(child, &status, 0) == child && status == 0 && option(fd) == 0);
    CHECK(!fcntl(fd, F_SETNOSIGPIPE, 1) && option(alias) == 1);
    CHECK(dup2(pair[1], fd) == fd && option(fd) == 0 && option(alias) == 1);
    CHECK(!shutdown(alias, SHUT_WR));
    *__error() = 0;
    ssize_t sent = send(alias, "s", 1, 0);
    int send_error = *__error();
    *__error() = 0;
    ssize_t written = write(alias, "w", 1);
    int write_error = *__error();
    printf("type=%d after shutdown: send=%ld/%d write=%ld/%d\n", type, sent, send_error, written, write_error);
    CHECK(sent == -1 && send_error == EPIPE && written == -1 && write_error == EPIPE);
    struct vec v = {"v", 1};
    struct message m = {.iov = &v, .count = 1};
    CHECK(writev(alias, &v, 1) == -1 && *__error() == EPIPE);
    CHECK(sendmsg(alias, &m, 0) == -1 && *__error() == EPIPE);
    CHECK(!fcntl(alias, F_SETNOSIGPIPE, 0) && !option(alias));
    CHECK(send(alias, "s", 1, MSG_NOSIGNAL) == -1 && *__error() == EPIPE);
    CHECK(sendmsg(alias, &m, MSG_NOSIGNAL) == -1 && *__error() == EPIPE);
    child = fork();
    CHECK(child >= 0);
    if (!child) {
        (void)send(alias, "s", 1, 0);
        _exit(2);
    }
    CHECK(waitpid(child, &status, 0) == child && (status & 127) == SIGPIPE);
    close(alias);
    close(fd);
    close(pair[1]);
    printf("type=%d: aliases, fork, reuse, send, write and SIGPIPE OK\n", type);
    return 0;
}

static int check_listener(void)
{
    struct { unsigned char len, family; char path[104]; } addr = {0, AF_UNIX, {0}};
    char dir[] = "/tmp/hg-flags-XXXXXX";
    CHECK(mkdtemp(dir) != 0);
    int n = snprintf(addr.path, sizeof(addr.path), "%s/s", dir);
    CHECK(n > 0 && (size_t)n < sizeof(addr.path));
    addr.len = (unsigned char)(2 + n + 1);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0), client = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(listener >= 0 && client >= 0);
    CHECK(!bind(listener, &addr, addr.len));
    CHECK(!fcntl(listener, F_SETNOSIGPIPE, 1) && !fcntl(listener, F_SETFL, O_NONBLOCK));
    CHECK(!listen(listener, 1));
    CHECK(!connect(client, &addr, addr.len));
    int child = accept(listener, 0, 0);
    CHECK(!unlink(addr.path) && !rmdir(dir));
    CHECK(child >= 0 && option(child) == 1 && nonblocking(child));
    CHECK(!fcntl(child, F_SETNOSIGPIPE, 0) && option(listener) == 1);
    close(child);
    close(client);
    close(listener);
    printf("local accept flags OK\n");
    return 0;
}

int main(void)
{
    // Check the default SIGPIPE disposition through waitpid. This also works
    // for an ordinary arm64 executable in a guest with arm64e C callbacks.
    CHECK(signal(SIGPIPE, 0) != (Handler)-1);
    CHECK(!check_listener());

    int pair[2];
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    CHECK(!fcntl(pair[0], F_SETNOSIGPIPE, 1));
    close(pair[1]);
    CHECK(write(pair[0], "w", 1) == -1 && *__error() == EPIPE);
    close(pair[0]);

    // Guest loopback DNS. Connecting also exercises iDroid's replacement
    // of the Internet socket and every local alias before the first send.
    const unsigned char dns[16] = {16, AF_INET, 0, 53, 127, 0, 0, 1};
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd >= 0 && !fcntl(fd, F_SETNOSIGPIPE, 1) && !fcntl(fd, F_SETFL, O_NONBLOCK));
    int alias = dup(fd);
    CHECK(alias >= 0 && !connect(fd, dns, sizeof(dns)));
    CHECK(option(fd) == 1 && fcntl(alias, F_GETNOSIGPIPE) == 1);
    CHECK(nonblocking(alias));
    CHECK(!fcntl(fd, F_SETNOSIGPIPE, 0) && option(alias) == 0);
    close(fd);
    close(alias);
    printf("peer close and private loopback flags OK\n");
    CHECK(!check_pair(SOCK_STREAM));
    CHECK(!check_pair(SOCK_DGRAM));
    CHECK(!socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    CHECK(!shutdown(pair[0], SHUT_RD));
    CHECK(write(pair[0], "r", 1) == 1);
    int other = dup(pair[0]);
    CHECK(other >= 0 && !shutdown(pair[0], SHUT_RDWR));
    CHECK(send(other, "d", 1, MSG_NOSIGNAL) == -1 && *__error() == EPIPE);
    close(other);
    close(pair[0]);
    close(pair[1]);
    printf("SHUT_RD and SHUT_RDWR OK\n");
    return 0;
}
