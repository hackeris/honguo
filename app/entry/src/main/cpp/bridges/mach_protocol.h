#ifndef DARWIN_FIXTURE_MACH_PROTOCOL_H
#define DARWIN_FIXTURE_MACH_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>

enum {
    MACH_FIXTURE_REQUEST_BITS = (21 << 8) | 19,
    MACH_FIXTURE_REPLY_BITS = 18 << 8,
    MACH_FIXTURE_SERVICE_PORT = 0x101,
    MACH_FIXTURE_REPLY_PORT = 0x102,
    MACH_FIXTURE_REQUEST_ID = 100,
    MACH_FIXTURE_REPLY_ID = 200,
    MACH_FIXTURE_TIMEOUT_MS = 4000,
};

struct fixture_mach_message {
    uint32_t bits;
    uint32_t size;
    uint32_t remote_port;
    uint32_t local_port;
    uint32_t voucher_port;
    int32_t id;
    uint32_t value;
    uint32_t reserved;
};

_Static_assert(sizeof(struct fixture_mach_message) == 32, "Mach fixture message size");

struct fixture_mach_reply {
    struct fixture_mach_message message;
    int32_t server_pid;
};

static inline bool fixture_mach_request_valid(const struct fixture_mach_message *message)
{
    return message->bits == MACH_FIXTURE_REQUEST_BITS && message->size == sizeof(*message) &&
        message->remote_port == MACH_FIXTURE_SERVICE_PORT && message->local_port == MACH_FIXTURE_REPLY_PORT &&
        message->voucher_port == 0 && message->id == MACH_FIXTURE_REQUEST_ID && message->reserved == 0;
}

static inline bool fixture_mach_reply_valid(const struct fixture_mach_message *message)
{
    return message->bits == MACH_FIXTURE_REPLY_BITS && message->size == sizeof(*message) &&
        message->remote_port == 0 && message->local_port == MACH_FIXTURE_REPLY_PORT &&
        message->voucher_port == 0 && message->id == MACH_FIXTURE_REPLY_ID && message->reserved == 0;
}

#endif
