// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace honguo::disk {

inline constexpr char endpoint[] = "/.honguo-disk.sock";
inline constexpr char prefix[] = ".idroid-attach-"; // kernel/diskimage.h

struct Request {
    char basename[256]{};
};

struct Reply {
    int32_t code = 0;
    char text[2048]{}; // fwprep's capacity and volume lines
};

inline bool peer(int socket, ucred &owner)
{
    socklen_t length = sizeof owner;
    return !getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &owner, &length) &&
           length == sizeof owner && owner.pid > 0 && owner.uid == geteuid();
}

inline int sendImage(int socket, const char *source)
{
    const char *slash = strrchr(source, '/');
    const char *name = slash ? slash + 1 : source;
    Request request;
    size_t length = strlen(name);
    if (!length || length >= sizeof request.basename) return EINVAL;
    memcpy(request.basename, name, length);

    // path::resolve already resolved guest symlinks. Pin that file. In
    // particular the worker never reopens an image by its display name.
    int image = open(source, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (image < 0) return errno;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    iovec data{&request, sizeof request};
    msghdr msg{};
    msg.msg_iov = &data;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    cmsghdr *pass = CMSG_FIRSTHDR(&msg);
    pass->cmsg_level = SOL_SOCKET;
    pass->cmsg_type = SCM_RIGHTS;
    pass->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(pass), &image, sizeof image);
    ssize_t n;
    do n = sendmsg(socket, &msg, MSG_NOSIGNAL); while (n < 0 && errno == EINTR);
    int error = n < 0 ? errno : (n != sizeof request ? EIO : 0);
    close(image);
    return error;
}

// Return an owned descriptor for the received image or a negative errno.
inline int receiveImage(int socket, Request &request)
{
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    iovec data{&request, sizeof request};
    msghdr msg{};
    msg.msg_iov = &data;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    ssize_t n;
    do n = recvmsg(socket, &msg, MSG_CMSG_CLOEXEC | MSG_TRUNC); while (n < 0 && errno == EINTR);
    if (n < 0) return -errno;
    // A single header fits. On 64-bit targets the alignment padding
    // can hold a second descriptor. Close even an unexpected extra one.
    static_assert(sizeof control < 2 * sizeof(cmsghdr));
    const auto *c = CMSG_FIRSTHDR(&msg);
    if (!c || c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS ||
        c->cmsg_len < CMSG_LEN(sizeof(int)) || c->cmsg_len > sizeof control) return -EPROTO;
    int image;
    memcpy(&image, CMSG_DATA(c), sizeof image);
    for (size_t i = 1; i < (c->cmsg_len - CMSG_LEN(0)) / sizeof(int); ++i) {
        int extra;
        memcpy(&extra, CMSG_DATA(c) + i * sizeof extra, sizeof extra);
        close(extra);
    }
    bool ok = n == sizeof request && !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) &&
              c->cmsg_len == CMSG_LEN(sizeof(int));
    struct stat st{};
    int flags = fcntl(image, F_GETFL);
    if (!ok || flags < 0 || (flags & (O_ACCMODE | O_PATH)) != O_RDONLY || fstat(image, &st) ||
        (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) || !request.basename[0] ||
        !memchr(request.basename, 0, sizeof request.basename) || strchr(request.basename, '/')) {
        close(image);
        return -EINVAL;
    }
    return image;
}

// A quiet socket remains connected throughout extraction. POLLIN or
// EAGAIN on a descriptor passed by the ability manager is not a hangup.
inline bool disconnected(int socket, int done)
{
    pollfd wait[] = {{socket, POLLRDHUP, 0}, {done, POLLIN, 0}};
    int rc;
    do rc = poll(wait, 2, -1); while (rc < 0 && errno == EINTR);
    return rc > 0 && !wait[1].revents && (wait[0].revents & (POLLHUP | POLLRDHUP));
}

inline int unpack(const char *root, const char *source, const char *dest, std::string *out)
{
    const std::string expected = std::string(root) + "/Volumes/" + prefix + std::to_string(getpid());
    if (expected != dest) {
        *out = "unexpected volume staging path";
        return EINVAL;
    }
    const std::string server = std::string(root) + "/.." + endpoint;
    sockaddr_un addr{};
    if (server.size() >= sizeof addr.sun_path) return ENAMETOOLONG;
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, server.c_str(), server.size() + 1);
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return errno;
    ucred owner{};
    int error;
    if (connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr)) error = errno;
    else if (!peer(fd, owner)) error = EPERM;
    else error = sendImage(fd, source);
    if (!error) {
        Reply reply;
        ssize_t n;
        do n = recv(fd, &reply, sizeof reply, MSG_TRUNC); while (n < 0 && errno == EINTR);
        if (n != sizeof reply || reply.code < 0 || !memchr(reply.text, 0, sizeof reply.text)) error = EIO;
        else {
            *out = reply.text;
            error = reply.code;
        }
    }
    close(fd);
    if (error && out->empty()) *out = "disk image worker: " + std::string(strerror(error));
    return error;
}

} // namespace honguo::disk
