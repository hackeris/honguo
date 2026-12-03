#include "fixture_runner.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/mman.h>

enum {
    MACH_HEADER_64_SIZE = 32,
    SEGMENT_COMMAND_64_SIZE = 72,
    SECTION_64_SIZE = 80,
    CPU_TYPE_ARM64 = 0x0100000c,
    MH_EXECUTE = 2,
    LC_SEGMENT_64 = 0x19,
    LC_SYMTAB = 0x2,
    LC_DYSYMTAB = 0xb,
    LC_LOAD_DYLINKER = 0xe,
    LC_UUID = 0x1b,
    LC_CODE_SIGNATURE = 0x1d,
    LC_FUNCTION_STARTS = 0x26,
    LC_DATA_IN_CODE = 0x29,
    LC_BUILD_VERSION = 0x32,
};

#define MH_MAGIC_64 UINT32_C(0xfeedfacf)
#define LC_DYLD_INFO_ONLY UINT32_C(0x80000022)
#define LC_MAIN UINT32_C(0x80000028)
#define S_ATTR_PURE_INSTRUCTIONS UINT32_C(0x80000000)

struct fixture_code {
    size_t offset;
    size_t length;
};

static uint32_t read_u32(const uint8_t *bytes)
{
    uint32_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static uint64_t read_u64(const uint8_t *bytes)
{
    uint64_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static bool fits(uint64_t offset, uint64_t length, uint64_t size)
{
    return offset <= size && length <= size - offset;
}

static bool read_segment(const uint8_t *cmd, size_t size, size_t image_size,
    struct fixture_code *code)
{
    if (size < SEGMENT_COMMAND_64_SIZE) {
        return false;
    }

    const uint64_t file_offset = read_u64(cmd + 40);
    const uint64_t file_size = read_u64(cmd + 48);
    const uint32_t protection = read_u32(cmd + 60);
    if (!fits(file_offset, file_size, image_size)) {
        return false;
    }

    if (memcmp(cmd + 8, "__TEXT", sizeof("__TEXT")) != 0) {
        return size == SEGMENT_COMMAND_64_SIZE && read_u32(cmd + 64) == 0 &&
            protection <= 1 &&
            (memcmp(cmd + 8, "__PAGEZERO", sizeof("__PAGEZERO")) == 0 ||
                memcmp(cmd + 8, "__LINKEDIT", sizeof("__LINKEDIT")) == 0);
    }

    if (code->length != 0 || size != SEGMENT_COMMAND_64_SIZE + SECTION_64_SIZE ||
        read_u32(cmd + 64) != 1 || protection != 5 || file_offset != 0) {
        return false;
    }

    const uint8_t *section = cmd + SEGMENT_COMMAND_64_SIZE;
    const uint64_t length = read_u64(section + 40);
    const uint32_t offset = read_u32(section + 48);
    const uint32_t flags = read_u32(section + 64);
    if (memcmp(section, "__text", sizeof("__text")) != 0 ||
        memcmp(section + 16, "__TEXT", sizeof("__TEXT")) != 0 ||
        (flags & S_ATTR_PURE_INSTRUCTIONS) == 0 || read_u32(section + 60) != 0 ||
        length == 0 || length > 4096 || ((offset | length) & 3) != 0 ||
        !fits(offset, length, file_size)) {
        return false;
    }

    code->offset = offset;
    code->length = (size_t)length;
    return true;
}

static bool read_fixture_code(const uint8_t *image, size_t size, struct fixture_code *code)
{
    if (size < MACH_HEADER_64_SIZE || read_u32(image) != MH_MAGIC_64 ||
        read_u32(image + 4) != CPU_TYPE_ARM64 || read_u32(image + 8) != 0 ||
        read_u32(image + 12) != MH_EXECUTE) {
        return false;
    }

    const uint32_t commands = read_u32(image + 16);
    const uint32_t command_bytes = read_u32(image + 20);
    if (!fits(MACH_HEADER_64_SIZE, command_bytes, size)) {
        return false;
    }

    const uint8_t *cmd = image + MACH_HEADER_64_SIZE;
    size_t remaining = command_bytes;
    uint64_t entry_offset = UINT64_MAX;
    for (uint32_t i = 0; i < commands; ++i) {
        if (remaining < 8) {
            return false;
        }
        const uint32_t kind = read_u32(cmd);
        const uint32_t length = read_u32(cmd + 4);
        if (length < 8 || length > remaining || (length & 7) != 0) {
            return false;
        }

        switch (kind) {
            case LC_SEGMENT_64:
                if (!read_segment(cmd, length, size, code)) {
                    return false;
                }
                break;
            case LC_MAIN:
                if (length != 24 || entry_offset != UINT64_MAX) {
                    return false;
                }
                entry_offset = read_u64(cmd + 8);
                break;
            case LC_DYLD_INFO_ONLY:
                if (length != 48 || read_u32(cmd + 12) || read_u32(cmd + 20) ||
                    read_u32(cmd + 28) || read_u32(cmd + 36)) {
                    return false;
                }
                break;
            case LC_DATA_IN_CODE:
                if (length != 16 || read_u32(cmd + 12) != 0) {
                    return false;
                }
                break;
            case LC_SYMTAB:
            case LC_DYSYMTAB:
            case LC_LOAD_DYLINKER:
            case LC_UUID:
            case LC_CODE_SIGNATURE:
            case LC_FUNCTION_STARTS:
            case LC_BUILD_VERSION:
                break;
            default:
                return false;
        }
        cmd += length;
        remaining -= length;
    }

    return remaining == 0 && code->length != 0 && entry_offset == code->offset &&
        code->offset >= MACH_HEADER_64_SIZE + (uint64_t)command_bytes;
}

struct fixture_result fixture_run(const uint8_t *image, size_t image_size)
{
    struct fixture_code code = {0};
    if (!read_fixture_code(image, image_size, &code)) {
        return (struct fixture_result){.stage = "Mach-O"};
    }

    void *memory = mmap(NULL, code.length, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        return (struct fixture_result){.stage = "mmap RW", .error_number = errno};
    }

    memcpy(memory, image + code.offset, code.length);
    if (mprotect(memory, code.length, PROT_READ | PROT_EXEC) != 0) {
        const int error = errno;
        munmap(memory, code.length);
        return (struct fixture_result){.stage = "mprotect RX", .error_number = error};
    }
    __builtin___clear_cache(memory, (char *)memory + code.length);

    typedef uint32_t (*fixture_entry)(uint32_t, uint32_t, uint32_t);
    const fixture_entry entry = (fixture_entry)(uintptr_t)memory;
    const uint32_t value = entry(6, 7, 0);
    const uint32_t second_value = entry(3, 5, 2);
    if (munmap(memory, code.length) != 0) {
        return (struct fixture_result){.stage = "munmap", .error_number = errno};
    }

    if (value != 42 || second_value != 17) {
        return (struct fixture_result){.stage = "返回值校验", .value = value};
    }
    return (struct fixture_result){.stage = "ok", .value = value};
}
