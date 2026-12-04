#include "memory_probe.h"

#include "bridges/mach_protocol.h"
#include "guest_memory.h"

#include <errno.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

enum operation {
    CHECK_IN = 1,
    COPY_IN,
    COPY_OUT,
    FINISH,
};

enum buffer_id {
    PATH_BUFFER,
    MACH_BUFFER,
    CROSS_PAGE_BUFFER,
    FAULT_EDGE_BUFFER,
    BAD_BUFFER,
    BUFFER_COUNT,
};

enum {
    PAYLOAD_SIZE = 128,
    EDGE_SIZE = 16,
    HALF_EDGE = EDGE_SIZE / 2,
};

struct packet {
    uint32_t operation;
    uint32_t sequence;
    uint32_t buffer;
    uint32_t offset;
    uint32_t length;
    int32_t status;
    uint8_t bytes[PAYLOAD_SIZE];
};

struct region {
    uint8_t *base;
    size_t size;
};

static const char guest_path[] = "/private/var/honguo";
static const uint8_t edge_bytes[EDGE_SIZE] = "cross-page-data";

static int peer_error(int error)
{
    // This socketpair was already connected. HarmonyOS may return ECONNREFUSED
    // when the NativeChildProcess closes its endpoint.
    return error == EPIPE || error == ECONNRESET || error == ENOTCONN || error == ECONNREFUSED ? -ESRCH : -error;
}

static int send_packet(int fd, const struct packet *packet)
{
    const ssize_t count = send(fd, packet, sizeof(*packet), MSG_NOSIGNAL | MSG_DONTWAIT);
    if (count < 0) {
        return peer_error(errno);
    }
    return count == sizeof(*packet) ? 0 : -EIO;
}

static int receive_packet(int fd, struct packet *packet)
{
    struct pollfd ready = {.fd = fd, .events = POLLIN};
    const int count = poll(&ready, 1, MACH_FIXTURE_TIMEOUT_MS);
    if (count < 0) {
        return peer_error(errno);
    }
    if (count == 0) {
        return -ETIMEDOUT;
    }
    const ssize_t bytes = recv(fd, packet, sizeof(*packet), MSG_TRUNC | MSG_DONTWAIT);
    if (bytes < 0) {
        return peer_error(errno);
    }
    if (bytes == 0) {
        return -ESRCH;
    }
    return bytes == sizeof(*packet) ? 0 : -EPROTO;
}

static int exchange(int fd, const struct packet *request, struct packet *reply)
{
    int status = send_packet(fd, request);
    if (status == 0) {
        status = receive_packet(fd, reply);
    }
    if (status != 0) {
        return status;
    }
    if (reply->operation != request->operation || reply->sequence != request->sequence ||
        reply->buffer != request->buffer || reply->offset != request->offset || reply->length != request->length) {
        return -EPROTO;
    }
    return reply->status;
}

static int transfer(int fd, uint32_t *sequence, enum operation operation, enum buffer_id buffer, uint32_t offset,
    void *bytes, size_t length)
{
    if (length > PAYLOAD_SIZE) {
        return -EINVAL;
    }
    struct packet request = {
        .operation = operation, .sequence = ++*sequence, .buffer = buffer, .offset = offset, .length = (uint32_t)length,
    };
    if (operation == COPY_OUT) {
        memcpy(request.bytes, bytes, length);
    }
    struct packet reply;
    const int status = exchange(fd, &request, &reply);
    if (status == 0 && operation == COPY_IN) {
        memcpy(bytes, reply.bytes, length);
    }
    return status;
}

static int send_path(int fd, uint32_t *sequence)
{
    char reply[sizeof(guest_path)];
    char path[sizeof(guest_path)];
    memcpy(path, guest_path, sizeof(path));
    int status = transfer(fd, sequence, COPY_OUT, PATH_BUFFER, 0, path, sizeof(path));
    if (status == 0) {
        status = transfer(fd, sequence, COPY_IN, PATH_BUFFER, 0, reply, sizeof(reply));
    }
    return status == 0 && memcmp(path, reply, sizeof(path)) != 0 ? -EBADMSG : status;
}

static int send_mach_reply(int fd, uint32_t *sequence)
{
    struct fixture_mach_message message;
    const int status = transfer(fd, sequence, COPY_IN, MACH_BUFFER, 0, &message, sizeof(message));
    if (status != 0 || !fixture_mach_request_valid(&message) || message.value != 41) {
        return status != 0 ? status : -EBADMSG;
    }
    message.bits = MACH_FIXTURE_REPLY_BITS;
    message.remote_port = 0;
    message.id = MACH_FIXTURE_REPLY_ID;
    message.value += 1;
    return transfer(fd, sequence, COPY_OUT, MACH_BUFFER, 0, &message, sizeof(message));
}

static int test_cross_page(int fd, uint32_t *sequence)
{
    uint8_t bytes[EDGE_SIZE];
    uint8_t result[EDGE_SIZE];
    memcpy(bytes, edge_bytes, sizeof(bytes));
    int status = transfer(fd, sequence, COPY_OUT, CROSS_PAGE_BUFFER, 0, bytes, sizeof(bytes));
    if (status == 0) {
        status = transfer(fd, sequence, COPY_IN, CROSS_PAGE_BUFFER, 0, result, sizeof(result));
    }
    return status == 0 && memcmp(bytes, result, sizeof(result)) != 0 ? -EBADMSG : status;
}

static int test_bad_read(int fd, uint32_t *sequence)
{
    uint8_t byte;
    const int status = transfer(fd, sequence, COPY_IN, BAD_BUFFER, 0, &byte, 1);
    return status == -EFAULT ? 0 : (status != 0 ? status : -EBADMSG);
}

static int test_bad_write(int fd, uint32_t *sequence)
{
    uint8_t byte = 31;
    const int status = transfer(fd, sequence, COPY_OUT, BAD_BUFFER, 0, &byte, 1);
    if (status != -EFAULT) {
        return status != 0 ? status : -EBADMSG;
    }
    const int beyond_region = transfer(fd, sequence, COPY_OUT, PATH_BUFFER, PAYLOAD_SIZE, &byte, 1);
    return beyond_region == -EFAULT ? 0 : (beyond_region != 0 ? beyond_region : -EBADMSG);
}

static int test_partial_write(int fd, uint32_t *sequence)
{
    uint8_t bytes[EDGE_SIZE];
    uint8_t result[HALF_EDGE];
    memcpy(bytes, edge_bytes, sizeof(bytes));
    int status = transfer(fd, sequence, COPY_OUT, FAULT_EDGE_BUFFER, 0, bytes, sizeof(bytes));
    if (status != -EFAULT) {
        return status != 0 ? status : -EBADMSG;
    }
    status = transfer(fd, sequence, COPY_IN, FAULT_EDGE_BUFFER, 0, result, sizeof(result));
    return status == 0 && memcmp(bytes, result, sizeof(result)) != 0 ? -EBADMSG : status;
}

struct memory_probe_result memory_probe_server(int fd, int32_t target_pid)
{
    struct memory_probe_result result = {.stage = "check-in", .target_pid = target_pid};
    const struct {
        const char *stage;
        uint32_t passed;
        int (*test)(int, uint32_t *);
    } cases[] = {
        {"path", MEMORY_PROBE_PATH, send_path},
        {"mach", MEMORY_PROBE_MACH, send_mach_reply},
        {"cross-page", MEMORY_PROBE_CROSS_PAGE, test_cross_page},
        {"bad-read", MEMORY_PROBE_BAD_READ, test_bad_read},
        {"bad-write", MEMORY_PROBE_BAD_WRITE, test_bad_write},
        {"partial-write", MEMORY_PROBE_PARTIAL_WRITE, test_partial_write},
    };
    struct packet check_in;
    result.status = receive_packet(fd, &check_in);
    if (result.status != 0) {
        return result;
    }
    if (check_in.operation != CHECK_IN || check_in.sequence != 0 || check_in.offset != (uint32_t)target_pid ||
        check_in.status != 0) {
        result.status = check_in.status != 0 ? check_in.status : -EPROTO;
        return result;
    }
    uint32_t sequence = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        result.stage = cases[i].stage;
        result.status = cases[i].test(fd, &sequence);
        if (result.status != 0) {
            return result;
        }
        result.checks |= cases[i].passed;
    }

    result.stage = "finish";
    const struct packet finish = {.operation = FINISH, .sequence = ++sequence};
    struct packet reply;
    result.status = exchange(fd, &finish, &reply);
    if (result.status != 0) {
        return result;
    }
    result.stage = "closed-peer";
    char byte;
    result.status = transfer(fd, &sequence, COPY_IN, PATH_BUFFER, 0, &byte, 1);
    if (result.status == -ESRCH) {
        result.status = 0;
        result.stage = "ok";
        result.checks |= MEMORY_PROBE_PEER_CLOSED;
    } else if (result.status == 0) {
        result.status = -EBADMSG;
    }
    return result;
}

static int perform_copy(const struct region regions[BUFFER_COUNT], const struct packet *request,
    struct packet *reply)
{
    if (request->buffer >= BUFFER_COUNT || request->length > sizeof(reply->bytes)) {
        return -EINVAL;
    }
    const struct region *region = &regions[request->buffer];
    if (request->offset > region->size || request->length > region->size - request->offset) {
        return -EFAULT;
    }
    uint8_t *address = region->base + request->offset;
    const long copied = request->operation == COPY_IN ? guest_memory_read(reply->bytes, address, request->length) :
        guest_memory_write(address, request->bytes, request->length);
    if (copied == (long)request->length) {
        return 0;
    }
    return copied < 0 ? (int)copied : -EFAULT;
}

static int target_loop(int fd, const struct region regions[BUFFER_COUNT], const char *path,
    const struct fixture_mach_message *message)
{
    const struct packet check_in = {.operation = CHECK_IN, .offset = (uint32_t)getpid(),
        .status = (int32_t)guest_memory_self_check()};
    int status = send_packet(fd, &check_in);
    if (status != 0 || check_in.status != 0) {
        return status != 0 ? status : check_in.status;
    }

    uint32_t sequence = 0;
    struct packet request;
    while ((status = receive_packet(fd, &request)) == 0) {
        if (request.sequence != ++sequence || request.status != 0) {
            return -EPROTO;
        }
        struct packet reply = {
            .operation = request.operation, .sequence = request.sequence, .buffer = request.buffer,
            .offset = request.offset, .length = request.length,
        };
        if (request.operation == FINISH) {
            if (memcmp(path, guest_path, sizeof(guest_path)) != 0 || !fixture_mach_reply_valid(message) ||
                message->value != 42) {
                reply.status = -EBADMSG;
            }
            status = send_packet(fd, &reply);
            return status != 0 ? status : reply.status;
        }
        if (request.operation != COPY_IN && request.operation != COPY_OUT) {
            return -EPROTO;
        }
        reply.status = perform_copy(regions, &request, &reply);
        status = send_packet(fd, &reply);
        if (status != 0) {
            return status;
        }
    }
    return status;
}

int memory_probe_target(int fd)
{
    const long page = sysconf(_SC_PAGESIZE);
    if (page <= EDGE_SIZE) {
        return -EINVAL;
    }
    uint8_t *mapping = mmap(NULL, (size_t)page * 3, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) {
        return -errno;
    }
    if (mprotect(mapping + page * 2, (size_t)page, PROT_NONE) != 0) {
        const int status = -errno;
        munmap(mapping, (size_t)page * 3);
        return status;
    }

    char path[PAYLOAD_SIZE] = {0};
    struct fixture_mach_message message = {.bits = MACH_FIXTURE_REQUEST_BITS, .size = sizeof(message),
        .remote_port = MACH_FIXTURE_SERVICE_PORT, .local_port = MACH_FIXTURE_REPLY_PORT,
        .id = MACH_FIXTURE_REQUEST_ID, .value = 41};
    const struct region regions[BUFFER_COUNT] = {
        [PATH_BUFFER] = {(uint8_t *)path, sizeof(path)},
        [MACH_BUFFER] = {(uint8_t *)&message, sizeof(message)},
        [CROSS_PAGE_BUFFER] = {mapping + page - HALF_EDGE, EDGE_SIZE},
        [FAULT_EDGE_BUFFER] = {mapping + page * 2 - HALF_EDGE, EDGE_SIZE},
        [BAD_BUFFER] = {mapping + page * 2, EDGE_SIZE},
    };
    const int status = target_loop(fd, regions, path, &message);
    munmap(mapping, (size_t)page * 3);
    return status;
}
