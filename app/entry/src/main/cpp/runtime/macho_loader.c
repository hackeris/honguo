#include "macho_loader.h"

#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum {
    MACH_HEADER_64_SIZE = 32,
    SEGMENT_COMMAND_64_SIZE = 72,
    SECTION_64_SIZE = 80,
    CPU_TYPE_ARM64 = 0x0100000c,
    MH_EXECUTE = 2,
    MH_DYLIB = 6,
    LC_SEGMENT_64 = 0x19,
    LC_SYMTAB = 0x2,
    LC_DYSYMTAB = 0xb,
    LC_LOAD_DYLIB = 0xc,
    LC_ID_DYLIB = 0xd,
    LC_LOAD_DYLINKER = 0xe,
    LC_UUID = 0x1b,
    LC_CODE_SIGNATURE = 0x1d,
    LC_FUNCTION_STARTS = 0x26,
    LC_DATA_IN_CODE = 0x29,
    LC_BUILD_VERSION = 0x32,
    MAX_IMAGE_SPAN = 1024 * 1024,
};

#define MH_MAGIC_64 UINT32_C(0xfeedfacf)
#define LC_DYLD_INFO_ONLY UINT32_C(0x80000022)
#define LC_MAIN UINT32_C(0x80000028)
#define S_ATTR_PURE_INSTRUCTIONS UINT32_C(0x80000000)

struct macho_segment {
    uint64_t vm_address;
    uint64_t vm_size;
    uint64_t file_offset;
    uint64_t file_size;
};

struct macho_layout {
    struct macho_segment text;
    struct macho_segment data;
    uint32_t code_offset;
    size_t code_size;
    bool constant_data;
    uint32_t data_index;
    uint64_t data_offset;
    uint64_t data_size;
    const char *dylib_name;
    struct macho_bytes bindings;
    struct macho_bytes exports;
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

static bool read_segment(const uint8_t *cmd, size_t size, size_t image_size, uint32_t index,
    struct macho_layout *layout)
{
    if (size < SEGMENT_COMMAND_64_SIZE) {
        return false;
    }

    const struct macho_segment segment = {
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
    const bool is_const = memcmp(cmd + 8, "__DATA_CONST", sizeof("__DATA_CONST")) == 0;
    if (!is_text && !is_data && !is_const) {
        return size == SEGMENT_COMMAND_64_SIZE && read_u32(cmd + 64) == 0 &&
            protection <= 1 &&
            (memcmp(cmd + 8, "__PAGEZERO", sizeof("__PAGEZERO")) == 0 ||
                memcmp(cmd + 8, "__LINKEDIT", sizeof("__LINKEDIT")) == 0);
    }

    struct macho_segment *target = is_text ? &layout->text : &layout->data;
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
    const char *name = is_const ? "__got" : is_text ? "__text" : "__data";
    if (memcmp(section, name, strlen(name) + 1) != 0 ||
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
        layout->code_size = (size_t)length;
    }
    if (!is_text) {
        layout->constant_data = is_const;
        layout->data_index = index;
        layout->data_offset = offset - segment.file_offset;
        layout->data_size = length;
        if (is_const && (length != sizeof(uintptr_t) ||
            (layout->data_offset % sizeof(uintptr_t)) != 0)) {
            return false;
        }
    }
    return true;
}

static bool read_dyld_info(const uint8_t *cmd, uint32_t length, struct macho_bytes image,
    struct macho_layout *layout)
{
    if (length != 48 || read_u32(cmd + 12) != 0 || read_u32(cmd + 28) != 0 ||
        read_u32(cmd + 36) != 0) {
        return false;
    }
    const uint32_t bind_offset = read_u32(cmd + 16);
    const uint32_t bind_size = read_u32(cmd + 20);
    const uint32_t export_offset = read_u32(cmd + 40);
    const uint32_t export_size = read_u32(cmd + 44);
    if (!fits(bind_offset, bind_size, image.size) || !fits(export_offset, export_size, image.size)) {
        return false;
    }
    layout->bindings = (struct macho_bytes){image.data + bind_offset, bind_size};
    layout->exports = (struct macho_bytes){image.data + export_offset, export_size};
    return true;
}

static bool read_layout(const uint8_t *image, size_t size, uint32_t file_type,
    struct macho_layout *layout)
{
    if (size < MACH_HEADER_64_SIZE || read_u32(image) != MH_MAGIC_64 ||
        read_u32(image + 4) != CPU_TYPE_ARM64 || read_u32(image + 8) != 0 ||
        read_u32(image + 12) != file_type) {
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
    uint32_t segment_index = 0;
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
                if (!read_segment(cmd, length, size, segment_index++, layout)) {
                    return false;
                }
                break;
            case LC_MAIN:
                if (file_type != MH_EXECUTE || length != 24 || entry_offset != UINT64_MAX ||
                    read_u64(cmd + 8) == UINT64_MAX) {
                    return false;
                }
                entry_offset = read_u64(cmd + 8);
                break;
            case LC_DYLD_INFO_ONLY:
                if (!read_dyld_info(cmd, length, (struct macho_bytes){image, size}, layout)) {
                    return false;
                }
                break;
            case LC_LOAD_DYLIB:
            case LC_ID_DYLIB: {
                if (length < 24 || layout->dylib_name != NULL ||
                    (kind == LC_ID_DYLIB) != (file_type == MH_DYLIB)) {
                    return false;
                }
                const uint32_t offset = read_u32(cmd + 8);
                if (offset < 24 || offset >= length || cmd[offset] == 0 ||
                    memchr(cmd + offset, 0, length - offset) == NULL) {
                    return false;
                }
                layout->dylib_name = (const char *)cmd + offset;
                break;
            }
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

    return remaining == 0 && layout->text.vm_size != 0 &&
        (file_type == MH_DYLIB || entry_offset == layout->code_offset) &&
        layout->code_offset >= MACH_HEADER_64_SIZE + (uint64_t)command_bytes;
}

int macho_seal_text(const struct macho_image *fixture)
{
    if (mprotect(fixture->exports.base, fixture->text_size, PROT_READ | PROT_EXEC) != 0) {
        return errno;
    }
    char *text = (char *)fixture->exports.base;
    __builtin___clear_cache(text, text + fixture->text_file_size);
    return 0;
}

int macho_seal_data(const struct macho_image *image)
{
    return mprotect(image->data, image->data_size, PROT_READ) == 0 ? 0 : errno;
}

int macho_unmap_image(const struct macho_image *image)
{
    return munmap(image->exports.base, image->size) == 0 ? 0 : errno;
}

struct macho_error macho_load_image(const uint8_t *image, size_t image_size,
    enum macho_load_kind kind, struct macho_image *fixture)
{
    const bool is_client = kind == MACHO_DYLIB_CLIENT;
    const bool needs_bridge = kind == MACHO_BRIDGE_DYLIB;
    const bool is_library = kind == MACHO_DYLIB || needs_bridge;
    const bool require_data = kind == MACHO_EXECUTABLE_WITH_DATA || is_client || needs_bridge;
    struct macho_layout layout = {0};
    if (!read_layout(image, image_size, is_library ? MH_DYLIB : MH_EXECUTE, &layout) ||
        (layout.data.vm_size != 0) != require_data || layout.constant_data != is_client ||
        (layout.bindings.size != 0) != is_client ||
        (needs_bridge && (layout.data_size != sizeof(uintptr_t) ||
            (layout.data_offset % sizeof(uintptr_t)) != 0)) ||
        (layout.dylib_name != NULL) != (is_client || is_library)) {
        return (struct macho_error){.stage = "Mach-O"};
    }

    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0 ||
        (layout.text.vm_address % page_size) != 0 || (layout.text.vm_size % page_size) != 0) {
        return (struct macho_error){.stage = "Mach-O 页对齐"};
    }

    uint64_t span = layout.text.vm_size;
    uint64_t data_offset = span;
    if (require_data) {
        if (layout.data.vm_address < layout.text.vm_address + layout.text.vm_size ||
            layout.data.file_offset < layout.text.file_size) {
            return (struct macho_error){.stage = "Mach-O 段重叠"};
        }
        data_offset = layout.data.vm_address - layout.text.vm_address;
        span = data_offset + layout.data.vm_size;
        if ((data_offset % page_size) != 0 || (layout.data.vm_size % page_size) != 0) {
            return (struct macho_error){.stage = "Mach-O 页对齐"};
        }
    }
    if (span > MAX_IMAGE_SPAN) {
        return (struct macho_error){.stage = "Mach-O 映射范围"};
    }

    uint8_t *memory = mmap(NULL, (size_t)span, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        return (struct macho_error){.stage = "mmap RW", .error_number = errno};
    }

    const size_t gap = (size_t)(data_offset - layout.text.vm_size);
    if (gap != 0 && mprotect(memory + (size_t)layout.text.vm_size, gap, PROT_NONE) != 0) {
        const int error = errno;
        munmap(memory, (size_t)span);
        return (struct macho_error){.stage = "mprotect 段间空隙", .error_number = error};
    }

    memcpy(memory, image, (size_t)layout.text.file_size);
    if (require_data) {
        memcpy(memory + (size_t)data_offset, image + (size_t)layout.data.file_offset,
            (size_t)layout.data.file_size);
    }
    const struct macho_image mapped = {
        .exports = {
            .trie = layout.exports,
            .base = memory,
            .code_offset = layout.code_offset,
            .code_size = layout.code_size,
        },
        .bindings = layout.bindings,
        .dylib_name = layout.dylib_name,
        .entry_address = (uintptr_t)(memory + layout.code_offset),
        .data = require_data ? memory + (size_t)data_offset : NULL,
        .size = (size_t)span,
        .text_size = (size_t)layout.text.vm_size,
        .text_file_size = (size_t)layout.text.file_size,
        .data_size = (size_t)layout.data.vm_size,
        .data_offset = layout.data_offset,
        .data_index = layout.data_index,
    };
    if (!needs_bridge) {
        const int error = macho_seal_text(&mapped);
        if (error != 0) {
            munmap(memory, (size_t)span);
            return (struct macho_error){.stage = "mprotect RX", .error_number = error};
        }
    }
    *fixture = mapped;
    return (struct macho_error){0};
}

struct macho_error macho_bind_library(const struct macho_image *client, const struct macho_image *library)
{
    if (client->dylib_name == NULL || library->dylib_name == NULL ||
        strcmp(client->dylib_name, library->dylib_name) != 0) {
        return (struct macho_error){.stage = "Mach-O dylib 依赖"};
    }
    const uint64_t offset = client->data_offset;
    if (client->data == NULL || !macho_bind_pointer(client->bindings, client->data_index, offset,
        client->data + (size_t)offset, &library->exports)) {
        return (struct macho_error){.stage = "Mach-O dylib 符号绑定"};
    }
    const int error = macho_seal_data(client);
    if (error != 0) {
        return (struct macho_error){.stage = "mprotect GOT", .error_number = error};
    }
    return (struct macho_error){0};
}
