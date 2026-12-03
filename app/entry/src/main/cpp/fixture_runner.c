#include "fixture_runner.h"
#include "fixture_binding.h"
#include "fixture_cli.h"
#include "fixture_gui.h"
#include "fixture_mach.h"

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
    MAX_FIXTURE_SPAN = 1024 * 1024,
};

enum fixture_kind {
    FIXTURE_COMPUTE,
    FIXTURE_COUNTER,
    FIXTURE_DYLIB_CLIENT,
    FIXTURE_DYLIB_LIBRARY,
    FIXTURE_BRIDGE_LIBRARY,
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
    size_t code_size;
    bool constant_data;
    uint32_t data_index;
    uint64_t data_offset;
    uint64_t data_size;
    const char *dylib_name;
    struct fixture_bytes bindings;
    struct fixture_bytes exports;
};

struct mapped_fixture {
    uint8_t *base;
    size_t size;
    uintptr_t entry_address;
    uint8_t *data;
    struct fixture_layout layout;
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
    const bool is_const = memcmp(cmd + 8, "__DATA_CONST", sizeof("__DATA_CONST")) == 0;
    if (!is_text && !is_data && !is_const) {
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

static bool read_dyld_info(const uint8_t *cmd, uint32_t length, struct fixture_bytes image,
    struct fixture_layout *layout)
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
    layout->bindings = (struct fixture_bytes){image.data + bind_offset, bind_size};
    layout->exports = (struct fixture_bytes){image.data + export_offset, export_size};
    return true;
}

static bool read_fixture_layout(const uint8_t *image, size_t size, uint32_t file_type,
    struct fixture_layout *layout)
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
                if (!read_dyld_info(cmd, length, (struct fixture_bytes){image, size}, layout)) {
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

static int seal_fixture_text(const struct mapped_fixture *fixture)
{
    if (mprotect(fixture->base, (size_t)fixture->layout.text.vm_size, PROT_READ | PROT_EXEC) != 0) {
        return errno;
    }
    char *text = (char *)fixture->base;
    __builtin___clear_cache(text, text + (size_t)fixture->layout.text.file_size);
    return 0;
}

static struct fixture_result map_fixture(const uint8_t *image, size_t image_size,
    enum fixture_kind kind, struct mapped_fixture *fixture)
{
    const bool is_client = kind == FIXTURE_DYLIB_CLIENT;
    const bool needs_bridge = kind == FIXTURE_BRIDGE_LIBRARY;
    const bool is_library = kind == FIXTURE_DYLIB_LIBRARY || needs_bridge;
    const bool require_data = kind == FIXTURE_COUNTER || is_client || needs_bridge;
    struct fixture_layout layout = {0};
    if (!read_fixture_layout(image, image_size, is_library ? MH_DYLIB : MH_EXECUTE, &layout) ||
        (layout.data.vm_size != 0) != require_data || layout.constant_data != is_client ||
        (layout.bindings.size != 0) != is_client ||
        (needs_bridge && (layout.data_size != sizeof(uintptr_t) ||
            (layout.data_offset % sizeof(uintptr_t)) != 0)) ||
        (layout.dylib_name != NULL) != (is_client || is_library)) {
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
    const struct mapped_fixture mapped = {
        .base = memory,
        .size = (size_t)span,
        .entry_address = (uintptr_t)(memory + layout.code_offset),
        .data = require_data ? memory + (size_t)data_offset : NULL,
        .layout = layout,
    };
    if (!needs_bridge) {
        const int error = seal_fixture_text(&mapped);
        if (error != 0) {
            munmap(memory, (size_t)span);
            return (struct fixture_result){.stage = "mprotect RX", .error_number = error};
        }
    }
    *fixture = mapped;
    return (struct fixture_result){0};
}

struct fixture_result fixture_run(const uint8_t *image, size_t image_size)
{
    struct mapped_fixture fixture;
    struct fixture_result result = map_fixture(image, image_size, FIXTURE_COMPUTE, &fixture);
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
    struct fixture_result result = map_fixture(image, image_size, FIXTURE_COUNTER, &fixture);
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

    result = map_fixture(image, image_size, FIXTURE_COUNTER, &fixture);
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

static struct fixture_exports image_exports(const struct mapped_fixture *image)
{
    return (struct fixture_exports){
        .trie = image->layout.exports,
        .base = image->base,
        .code_offset = image->layout.code_offset,
        .code_size = image->layout.code_size,
    };
}

static struct fixture_result bind_library(const struct mapped_fixture *client,
    const struct mapped_fixture *library)
{
    if (strcmp(client->layout.dylib_name, library->layout.dylib_name) != 0) {
        return (struct fixture_result){.stage = "Mach-O dylib 依赖"};
    }
    const struct fixture_exports exports = image_exports(library);
    const uint64_t offset = client->layout.data_offset;
    if (!fixture_bind_pointer(client->layout.bindings, client->layout.data_index, offset,
        client->data + (size_t)offset, &exports)) {
        return (struct fixture_result){.stage = "Mach-O dylib 符号绑定"};
    }
    if (mprotect(client->data, (size_t)client->layout.data.vm_size, PROT_READ) != 0) {
        return (struct fixture_result){.stage = "mprotect GOT", .error_number = errno};
    }
    return (struct fixture_result){0};
}

static struct fixture_result link_and_run(const struct mapped_fixture *client,
    const struct mapped_fixture *library)
{
    const struct fixture_result bound = bind_library(client, library);
    if (bound.stage != NULL) {
        return bound;
    }

    typedef uint32_t (*linked_entry)(uint32_t, uint32_t);
    const linked_entry entry = (linked_entry)client->entry_address;
    const uint32_t first = entry(19, 23);
    const uint32_t second = entry(7, 4);
    return (struct fixture_result){
        .stage = (first == 42 && second == 11) ? "ok" : "dylib 返回值校验",
        .value = first,
        .second_value = second,
    };
}

struct fixture_result fixture_run_linked(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size)
{
    struct mapped_fixture client;
    struct fixture_result result = map_fixture(image, image_size, FIXTURE_DYLIB_CLIENT, &client);
    if (result.stage != NULL) {
        return result;
    }

    struct mapped_fixture library;
    result = map_fixture(dylib, dylib_size, FIXTURE_DYLIB_LIBRARY, &library);
    if (result.stage == NULL) {
        result = link_and_run(&client, &library);
        if (munmap(library.base, library.size) != 0 && strcmp(result.stage, "ok") == 0) {
            result = (struct fixture_result){.stage = "munmap dylib", .error_number = errno};
        }
    }
    if (munmap(client.base, client.size) != 0 && strcmp(result.stage, "ok") == 0) {
        result = (struct fixture_result){.stage = "munmap", .error_number = errno};
    }
    return result;
}

typedef bool (*bridge_installer)(const struct fixture_exports *, void *);

static struct fixture_result activate_bridge_library(const struct mapped_fixture *client,
    const struct mapped_fixture *library, bridge_installer install)
{
    const struct fixture_exports exports = image_exports(library);
    if (!install(&exports, library->data + (size_t)library->layout.data_offset)) {
        return (struct fixture_result){.stage = "Darwin 调用桥"};
    }
    if (mprotect(library->data, (size_t)library->layout.data.vm_size, PROT_READ) != 0) {
        return (struct fixture_result){.stage = "mprotect 调用桥", .error_number = errno};
    }
    const int error = seal_fixture_text(library);
    if (error != 0) {
        return (struct fixture_result){.stage = "mprotect RX", .error_number = error};
    }
    return bind_library(client, library);
}

static struct fixture_result load_bridge_client(struct fixture_bytes executable_image,
    struct fixture_bytes library_image, struct mapped_fixture *client, struct mapped_fixture *library,
    bridge_installer install)
{
    struct fixture_result result = map_fixture(executable_image.data, executable_image.size,
        FIXTURE_DYLIB_CLIENT, client);
    if (result.stage != NULL) {
        return result;
    }
    result = map_fixture(library_image.data, library_image.size, FIXTURE_BRIDGE_LIBRARY, library);
    if (result.stage == NULL) {
        result = activate_bridge_library(client, library, install);
        if (result.stage == NULL) {
            return result;
        }
        munmap(library->base, library->size);
    }
    munmap(client->base, client->size);
    return result;
}

static int unmap_bridge_client(const struct mapped_fixture *client, const struct mapped_fixture *library)
{
    const int library_error = munmap(library->base, library->size) == 0 ? 0 : errno;
    const int client_error = munmap(client->base, client->size) == 0 ? 0 : errno;
    return library_error != 0 ? library_error : client_error;
}

struct fixture_cli_result fixture_run_cli(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size, const char *argument, size_t argument_size)
{
    if (argument == NULL || argument_size > FIXTURE_CLI_MAX_ARGUMENT ||
        strnlen(argument, argument_size + 1) != argument_size) {
        return (struct fixture_cli_result){.stage = "CLI 参数"};
    }

    struct mapped_fixture client;
    struct mapped_fixture library;
    const struct fixture_result loaded = load_bridge_client((struct fixture_bytes){image, image_size},
        (struct fixture_bytes){dylib, dylib_size}, &client, &library, fixture_cli_patch_write);
    if (loaded.stage != NULL) {
        return (struct fixture_cli_result){.stage = loaded.stage, .error_number = loaded.error_number};
    }

    struct fixture_cli_result result = fixture_cli_call(client.entry_address, argument, argument_size);
    const int error = unmap_bridge_client(&client, &library);
    if (error != 0 && strcmp(result.stage, "ok") == 0) {
        result.stage = "munmap";
        result.error_number = error;
    }
    return result;
}

struct fixture_mach_result fixture_run_mach(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size)
{
    struct mapped_fixture client;
    struct mapped_fixture library;
    const struct fixture_result loaded = load_bridge_client((struct fixture_bytes){image, image_size},
        (struct fixture_bytes){dylib, dylib_size}, &client, &library, fixture_mach_patch);
    if (loaded.stage != NULL) {
        return (struct fixture_mach_result){.stage = loaded.stage, .error_number = loaded.error_number};
    }

    struct fixture_mach_result result = fixture_mach_call(client.entry_address);
    const int error = unmap_bridge_client(&client, &library);
    if (error != 0 && strcmp(result.stage, "ok") == 0) {
        result.stage = "munmap";
        result.error_number = error;
    }
    return result;
}

struct fixture_gui_result fixture_run_gui(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size, int32_t x, int32_t y)
{
    if (x < 0 || x >= FIXTURE_GUI_WIDTH || y < 0 || y >= FIXTURE_GUI_HEIGHT) {
        return (struct fixture_gui_result){.stage = "Core Graphics 输入坐标"};
    }

    struct mapped_fixture client;
    struct mapped_fixture library;
    const struct fixture_result loaded = load_bridge_client((struct fixture_bytes){image, image_size},
        (struct fixture_bytes){dylib, dylib_size}, &client, &library, fixture_gui_install);
    if (loaded.stage != NULL) {
        return (struct fixture_gui_result){.stage = loaded.stage, .error_number = loaded.error_number};
    }

    struct fixture_gui_result result = fixture_gui_call(client.entry_address, x, y);
    const int error = unmap_bridge_client(&client, &library);
    if (error != 0 && strcmp(result.stage, "ok") == 0) {
        result.stage = "munmap";
        result.error_number = error;
    }
    return result;
}
