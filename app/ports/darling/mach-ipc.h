#ifndef HONGUO_DARLING_MACH_IPC_H
#define HONGUO_DARLING_MACH_IPC_H

#include <mach/mach.h>
#include <stdint.h>

#define IPC_SERVICE "app.hackeris.honguo.ipc"
#define IPC_REQUEST_ID 4100
#define IPC_REPLY_ID 4101
#define IPC_TIMEOUT_MS 3000

struct ipc_message {
    mach_msg_header_t header;
    int32_t value;
    int32_t server_pid;
};

struct ipc_receive {
    struct ipc_message message;
    mach_msg_max_trailer_t trailer;
};

#endif
