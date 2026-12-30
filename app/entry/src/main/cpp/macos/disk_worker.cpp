// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/disk_wire.h"
#include "session.h"
#include <AbilityKit/native_child_process.h>
#include <sys/eventfd.h>
#include <poll.h>
#include <thread>

extern "C" int HonguoAttachDisk(char *home, int pid, int image, char *label, char *output, int capacity);

namespace honguo::disk {
namespace {

int serve(int socket, char *home, Reply &reply)
{
    ucred sender{};
    if (!peer(socket, sender)) return EPERM;
    Request request{};
    int image = receiveImage(socket, request);
    if (image < 0) return -image;
    // The CLI uses FWPREP_PARENT. Here the sender is a guest process,
    // not our parent. Stop this one-shot worker if that connection dies.
    int done = eventfd(0, EFD_CLOEXEC);
    if (done < 0) {
        int error = errno;
        close(image);
        return error;
    }
    std::thread watch([socket, done] {
        if (disconnected(socket, done)) _exit(ECANCELED);
    });
    // The Go entry takes ownership of the image descriptor.
    int code = HonguoAttachDisk(home, sender.pid, image, request.basename, reply.text, sizeof reply.text);
    const uint64_t finished = 1;
    while (write(done, &finished, sizeof finished) < 0 && errno == EINTR) {}
    watch.join();
    close(done);
    return code;
}

} // namespace
} // namespace honguo::disk

extern "C" __attribute__((visibility("default"))) void RunHonguoDisk(NativeChildProcess_Args args)
{
    int socket = -1;
    for (const auto *item = args.fdList.head; item; item = item->next)
        if (item->fdName && !strcmp(item->fdName, honguo::kControl)) socket = item->fd;
    if (socket < 0 || !args.entryParams || args.entryParams[0] != '/') return;
    honguo::disk::Reply reply{};
    reply.code = honguo::disk::serve(socket, args.entryParams, reply);
    send(socket, &reply, sizeof reply, MSG_NOSIGNAL);
    close(socket);
}
