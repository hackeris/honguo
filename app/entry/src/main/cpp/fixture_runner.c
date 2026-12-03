#include "fixture_runner.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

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
    MAX_FIXTURE_SPAN = 1024 * 1024,
};

#define MH_MAGIC_64 UINT32_C(0xfeedfacf)
#define LC_DYLD_INFO_ONLY UINT32_C(0x80000022)
#define LC_MAIN UINT32_C(0x80000028)
#define S_ATTR_PURE_INSTRUCTIONS UINT32_C(0x80000000)

struct fixture_segment {
    uint64_t vm_address;
    uint64_t vm_size;
    uint64_t file_offset;
    uint64_t file_size;
};

struct fixture_layout {
    struct fixture_segment text;
    struct fixture_segment data;
    uint32_t code_offset;
};

struct mapped_fixture {
    uint8_t *base;
    size_t size;
    uintptr_t entry_address;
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
    struct fixture_layout *layout)
{
    if (size < SEGMENT_COMMAND_64_SIZE) {
        return false;
    }

    const struct fixture_segment segment = {
        .vm_address = read_u64(cmd + 24),
        .vm_size = read_u64(cmd + 32),
        .file_offset = read_u64(cmd + 40),
        .file_size = read_u64(cmd + 48),
    };
    const uint32_t protection = read_u32(cmd + 60);
    if (!fits(segment.file_offset, segment.file_size, image_size) ||
        !fits(segment.vm_address, segment.vm_size, UINT64_MAX) || segment.file_size > segment.vm_size) {
        return false;
    }

    const bool is_text = memcmp(cmd + 8, "__TEXT", sizeof("__TEXT")) == 0;
    const bool is_data = memcmp(cmd + 8, "__DATA", sizeof("__DATA")) == 0;
    if (!is_text && !is_data) {
        return size == SEGMENT_COMMAND_64_SIZE && read_u32(cmd + 64) == 0 &&
            protection <= 1 &&
            (memcmp(cmd + 8, "__PAGEZERO", sizeof("__PAGEZERO")) == 0 ||
                memcmp(cmd + 8, "__LINKEDIT", sizeof("__LINKEDIT")) == 0);
    }

    struct fixture_segment *target = is_text ? &layout->text : &layout->data;
    const uint32_t expected_protection = is_text ? PROT_READ | PROT_EXEC : PROT_READ | PROT_WRITE;
    if (target->vm_size != 0 || size != SEGMENT_COMMAND_64_SIZE + SECTION_64_SIZE ||
        read_u32(cmd + 64) != 1 || protection != expected_protection || segment.file_size == 0 ||
        (is_text && segment.file_offset != 0)) {
        return false;
    }

    const uint8_t *section = cmd + SEGMENT_COMMAND_64_SIZE;
    const uint64_t length = read_u64(section + 40);
    const uint32_t offset = read_u32(section + 48);
    const uint32_t flags = read_u32(section + 64);
    if (memcmp(section, is_text ? "__text" : "__data", sizeof("__text")) != 0 ||
        memcmp(section + 16, cmd + 8, 16) != 0 ||
        ((flags & S_ATTR_PURE_INSTRUCTIONS) != 0) != is_text || read_u32(section + 60) != 0 ||
        length == 0 || ((offset | length) & 3) != 0 || offset < segment.file_offset ||
        !fits(offset - segment.file_offset, length, segment.file_size) ||
        read_u64(section + 32) != segment.vm_address + (offset - segment.file_offset)) {
        return false;
    }

    *target = segment;
    if (is_text) {
        layout->code_offset = offset;
    }
    return true;
}

static bool read_fixture_layout(const uint8_t *image, size_t size, struct fixture_layout *layout)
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
                if (!read_segment(cmd, length, size, layout)) {
                    return false;
                }
                break;
            case LC_MAIN:
                if (length != 24 || entry_offset != UINT64_MAX || read_u64(cmd + 8) == UINT64_MAX) {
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

    return remaining == 0 && layout->text.vm_size != 0 && entry_offset == layout->code_offset &&
        layout->code_offset >= MACH_HEADER_64_SIZE + (uint64_t)command_bytes;
}

static struct fixture_result map_fixture(const uint8_t *image, size_t image_size, bool require_data,
    struct mapped_fixture *fixture)
{
    struct fixture_layout layout = {0};
    if (!read_fixture_layout(image, image_size, &layout) ||
        (layout.data.vm_size != 0) != require_data) {
        return (struct fixture_result){.stage = "Mach-O"};
    }

    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0 ||
        (layout.text.vm_address % page_size) != 0 || (layout.text.vm_size % page_size) != 0) {
        return (struct fixture_result){.stage = "Mach-O 页对齐"};
    }

    uint64_t span = layout.text.vm_size;
    uint64_t data_offset = span;
    if (require_data) {
        if (layout.data.vm_address < layout.text.vm_address + layout.text.vm_size ||
            layout.data.file_offset < layout.text.file_size) {
            return (struct fixture_result){.stage = "Mach-O 段重叠"};
        }
        data_offset = layout.data.vm_address - layout.text.vm_address;
        span = data_offset + layout.data.vm_size;
        if ((data_offset % page_size) != 0 || (layout.data.vm_size % page_size) != 0) {
            return (struct fixture_result){.stage = "Mach-O 页对齐"};
        }
    }
    if (span > MAX_FIXTURE_SPAN) {
        return (struct fixture_result){.stage = "Mach-O 映射范围"};
    }

    uint8_t *memory = mmap(NULL, (size_t)span, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        return (struct fixture_result){.stage = "mmap RW", .error_number = errno};
    }

    const size_t gap = (size_t)(data_offset - layout.text.vm_size);
    if (gap != 0 && mprotect(memory + (size_t)layout.text.vm_size, gap, PROT_NONE) != 0) {
        const int error = errno;
        munmap(memory, (size_t)span);
        return (struct fixture_result){.stage = "mprotect 段间空隙", .error_number = error};
    }

    memcpy(memory, image, (size_t)layout.text.file_size);
    if (require_data) {
        memcpy(memory + (size_t)data_offset, image + (size_t)layout.data.file_offset,
            (size_t)layout.data.file_size);
    }
    if (mprotect(memory, (size_t)layout.text.vm_size, PROT_READ | PROT_EXEC) != 0) {
        const int error = errno;
        munmap(memory, (size_t)span);
        return (struct fixture_result){.stage = "mprotect RX", .error_number = error};
    }
    __builtin___clear_cache((char *)memory, (char *)memory + (size_t)layout.text.file_size);

    *fixture = (struct mapped_fixture){
        .base = memory,
        .size = (size_t)span,
        .entry_address = (uintptr_t)(memory + layout.code_offset),
    };
    return (struct fixture_result){0};
}

struct fixture_result fixture_run(const uint8_t *image, size_t image_size)
{
    struct mapped_fixture fixture;
    struct fixture_result result = map_fixture(image, image_size, false, &fixture);
    if (result.stage != NULL) {
        return result;
    }

    typedef uint32_t (*fixture_entry)(uint32_t, uint32_t, uint32_t);
    const fixture_entry entry = (fixture_entry)fixture.entry_address;
    const uint32_t value = entry(6, 7, 0);
    const uint32_t second_value = entry(3, 5, 2);
    if (munmap(fixture.base, fixture.size) != 0) {
        return (struct fixture_result){.stage = "munmap", .error_number = errno};
    }

    if (value != 42 || second_value != 17) {
        return (struct fixture_result){.stage = "返回值校验", .value = value};
    }
    return (struct fixture_result){.stage = "ok", .value = value};
}

struct fixture_result fixture_run_counter(const uint8_t *image, size_t image_size)
{
    struct mapped_fixture fixture;
    struct fixture_result result = map_fixture(image, image_size, true, &fixture);
    if (result.stage != NULL) {
        return result;
    }

    typedef uint32_t (*counter_entry)(void);
    const counter_entry entry = (counter_entry)fixture.entry_address;
    const uint32_t first = entry();
    const uint32_t second = entry();
    if (munmap(fixture.base, fixture.size) != 0) {
        return (struct fixture_result){.stage = "munmap", .error_number = errno};
    }

    result = map_fixture(image, image_size, true, &fixture);
    if (result.stage != NULL) {
        return result;
    }
    const uint32_t reloaded = ((counter_entry)fixture.entry_address)();
    if (munmap(fixture.base, fixture.size) != 0) {
        return (struct fixture_result){.stage = "munmap", .error_number = errno};
    }

    return (struct fixture_result){
        .stage = (first == 41 && second == 42 && reloaded == 41) ? "ok" : "计数器返回值校验",
        .value = first,
        .second_value = second,
        .reloaded_value = reloaded,
    };
}
