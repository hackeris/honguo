// SPDX-License-Identifier: GPL-3.0-or-later
#include "app_extractor.h"
#include "session.h"

#include <AbilityKit/native_child_process.h>
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>

namespace honguo::downloads {

#ifdef HONGUO_IKERNEL
static int extract(std::string &files, const ExtractRequest &request)
{
    // Separate from the running kernel and GPU session. Queue the entire
    // request before spawn so the child never waits for a second UI call.
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return errno;
    if (send(pair[0], &request, sizeof request, MSG_NOSIGNAL) != sizeof request) {
        const int error = errno;
        close(pair[0]);
        close(pair[1]);
        return error ? error : EIO;
    }

    std::string key(kControl);
    NativeChildProcess_Fd input{key.data(), pair[1], nullptr};
    NativeChildProcess_Args args{files.data(), {&input}};
    NativeChildProcess_Options options{};
    options.isolationMode = NCP_ISOLATION_MODE_NORMAL;
    int32_t child = -1;
    auto status = OH_Ability_StartNativeChildProcess(kExtractor, args, options, &child);
    close(pair[1]);
    int32_t error = EIO;
    if (!status && child > 0 && child != getpid()) {
        ssize_t bytes;
        do {
            bytes = recv(pair[0], &error, sizeof error, MSG_TRUNC);
        } while (bytes < 0 && errno == EINTR);
        if (bytes != sizeof error || error < 0) error = EIO;
    }
    close(pair[0]);
    return error;
}
#endif

int extractApps(std::string files, const std::string &name, const std::string &identity)
{
    ExtractRequest request{};
    if (files.empty() || files.front() != '/' || name.empty() || name.size() >= sizeof request.name ||
        identity.empty() || identity.size() >= sizeof request.identity) return EINVAL;
    memcpy(request.name, name.data(), name.size());
    memcpy(request.identity, identity.data(), identity.size());
#ifdef HONGUO_IKERNEL
    return extract(files, request);
#else
    return ENOSYS;
#endif
}

} // namespace honguo::downloads
