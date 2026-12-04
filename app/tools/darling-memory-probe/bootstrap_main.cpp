#include <darlingserver/rpc.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
struct sockaddr_un __dserver_socket_address_data;
int __dserver_main_thread_socket_fd;
}

namespace DarlingServer::Call {
struct Process {
    std::string path;
    const std::string& vchrootPath() const { return path; }
};
struct Thread {
    std::shared_ptr<Process> target;
    std::shared_ptr<Process> process() const { return target; }
};
struct VchrootPathInline {
    std::weak_ptr<Thread> _thread;
    dserver_rpc_reply_vchroot_path_inline_t reply{};
    void _sendReply(int status, uint64_t length, const dserver_vchroot_path_payload_t& path)
    {
        reply.header = {dserver_callnum_vchroot_path_inline, status};
        reply.body = {length, path};
    }
    void processCall();
};
}

#include "vchroot_handler.inc"

static struct sockaddr_un address(const char* role)
{
    struct sockaddr_un out{};
    out.sun_family = AF_UNIX;
    snprintf(out.sun_path + 1, sizeof(out.sun_path) - 1, "honguo-vchroot-%ld-%s", static_cast<long>(getpid()), role);
    return out;
}

static int open_endpoint(const struct sockaddr_un& name)
{
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    const struct timeval limit{3, 0};
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)) != 0 ||
        bind(fd, reinterpret_cast<const struct sockaddr*>(&name), sizeof(name)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int serve(int socket, const std::string path_cases[], size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        dserver_rpc_call_vchroot_path_inline_t call;
        struct sockaddr_un client{};
        socklen_t size = sizeof(client);
        if (recvfrom(socket, &call, sizeof(call), MSG_TRUNC, reinterpret_cast<struct sockaddr*>(&client), &size)
                != sizeof(call) || call.header.number != dserver_callnum_vchroot_path_inline) {
            return 1;
        }
        DarlingServer::Call::VchrootPathInline handler{};
        auto thread = std::make_shared<DarlingServer::Call::Thread>();
        if (i + 1 < count) {
            thread->target = std::make_shared<DarlingServer::Call::Process>(DarlingServer::Call::Process{path_cases[i]});
            handler._thread = thread;
        }
        handler.processCall();
        if (sendto(socket, &handler.reply, sizeof(handler.reply), 0, reinterpret_cast<struct sockaddr*>(&client), size)
            != sizeof(handler.reply)) {
            return 1;
        }
    }
    return 0;
}

int main()
{
    __dserver_socket_address_data = address("server");
    const int server = open_endpoint(__dserver_socket_address_data);
    __dserver_main_thread_socket_fd = open_endpoint(address("client"));
    if (server < 0 || __dserver_main_thread_socket_fd < 0) {
        perror("opening RPC endpoints");
        return 1;
    }
    const std::string paths[] = {"/private/var/honguo", "", std::string(4095, 'a'), std::string(4096, 'b'), ""};
    const int statuses[] = {0, 0, 0, -ENAMETOOLONG, -ESRCH};
    const pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }
    if (pid == 0) {
        close(__dserver_main_thread_socket_fd);
        _exit(serve(server, paths, sizeof(paths) / sizeof(paths[0])));
    }
    close(server);
    bool verified = true;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        uint64_t length = UINT64_MAX;
        dserver_vchroot_path_payload_t payload;
        const int status = dserver_rpc_vchroot_path_inline(&length, &payload);
        const uint64_t expected_length = status == 0 ? paths[i].size() : 0;
        const bool match = status == statuses[i] && length == expected_length &&
            expected_length < sizeof(payload.bytes) && payload.bytes[expected_length] == '\0' &&
            (status != 0 || memcmp(payload.bytes, paths[i].data(), expected_length) == 0);
        printf("case=%zu status=%d length=%lu match=%d\n", i + 1, status, static_cast<unsigned long>(length), match);
        verified = verified && match;
    }
    close(__dserver_main_thread_socket_fd);
    int status;
    const bool clean_exit = waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    return verified && clean_exit ? 0 : 1;
}
