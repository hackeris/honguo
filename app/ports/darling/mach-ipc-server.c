#include "mach-ipc.h"

#include <servers/bootstrap.h>
#include <stdio.h>
#include <unistd.h>

int main(void)
{
    mach_port_t service;
    kern_return_t status = bootstrap_check_in(bootstrap_port, IPC_SERVICE, &service);
    if (status != KERN_SUCCESS) {
        fprintf(stderr, "bootstrap_check_in: %d\n", status);
        return 1;
    }

    for (;;) {
        struct ipc_receive buffer = {0};
        status = mach_msg(&buffer.message.header, MACH_RCV_MSG, 0, sizeof(buffer),
            service, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        if (status != MACH_MSG_SUCCESS) {
            fprintf(stderr, "mach_msg receive: %#x\n", status);
            return 1;
        }
        const struct ipc_message *request = &buffer.message;
        if (request->header.msgh_id != IPC_REQUEST_ID || request->header.msgh_size != sizeof(*request) ||
            request->header.msgh_remote_port == MACH_PORT_NULL ||
            (request->header.msgh_bits & MACH_MSGH_BITS_COMPLEX) || request->value != 41) {
            mach_msg_destroy(&buffer.message.header);
            continue;
        }
        struct ipc_message reply = {
            .header = {
                .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0),
                .msgh_size = sizeof(struct ipc_message),
                .msgh_remote_port = request->header.msgh_remote_port,
                .msgh_id = IPC_REPLY_ID,
            },
            .value = request->value + 1,
            .server_pid = getpid(),
        };
        status = mach_msg(&reply.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(reply), 0,
            MACH_PORT_NULL, IPC_TIMEOUT_MS, MACH_PORT_NULL);
        if (status != MACH_MSG_SUCCESS) {
            fprintf(stderr, "mach_msg reply: %#x\n", status);
            return 1;
        }
    }
}
