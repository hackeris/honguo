#include "macho_program.h"

#include "macho_fixups.h"

#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum {
    MACHO_HEADER_SIZE = 32,
    SEGMENT_SIZE = 72,
    SECTION_SIZE = 80,
    ARM64 = 0x0100000c,
    MACOS = 1,
    EXECUTABLE = 2,
    LC_SYMTAB = 0x2,
    LC_DYSYMTAB = 0xb,
    LC_LOAD_DYLIB = 0xc,
    LC_LOAD_DYLINKER = 0xe,
    LC_SEGMENT_64 = 0x19,
    LC_UUID = 0x1b,
    LC_CODE_SIGNATURE = 0x1d,
    LC_FUNCTION_STARTS = 0x26,
    LC_DATA_IN_CODE = 0x29,
    LC_SOURCE_VERSION = 0x2a,
    LC_BUILD_VERSION = 0x32,
    MAX_SEGMENTS = 16,
    MAX_LIBRARIES = 16,
    MAX_PROGRAM_SIZE = 32 * 1024 * 1024,
};

#define ARM64_MAGIC UINT32_C(0xfeedfacf)
#define LC_DYLD_INFO_ONLY UINT32_C(0x80000022)
#define LC_MAIN UINT32_C(0x80000028)
#define INSTRUCTIONS UINT32_C(0x80000000)

struct program_segment {
    uint64_t address;
    uint64_t size;
    uint64_t file_offset;
    uint64_t file_size;
    int protection;
    bool mapped;
};

struct program_layout {
    struct program_segment segments[MAX_SEGMENTS];
    unsigned segment_count;
    const char *libraries[MAX_LIBRARIES];
    unsigned library_count;
    struct macho_bytes rebase;
    struct macho_bytes bind;
    struct macho_bytes lazy;
    bool has_dyld_info;
    bool macos;
    uint64_t text_address;
    uint64_t code_offset;
    uint64_t code_size;
    uint64_t entry_offset;
};

struct link_context {
    const struct program_layout *layout;
    struct macho_program *program;
    macho_import_resolver resolve;
};

static uint32_t number32(const uint8_t *bytes)
{
    uint32_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static uint64_t number64(const uint8_t *bytes)
{
    uint64_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static bool fits(uint64_t offset, uint64_t size, uint64_t limit)
{
    return offset <= limit && size <= limit - offset;
}

static bool read_text(const uint8_t *section, uint32_t count, const struct program_segment *segment,
    struct program_layout *layout)
{
    if (layout->code_size != 0 || segment->file_offset != 0 ||
        segment->protection != (PROT_READ | PROT_EXEC)) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i, section += SECTION_SIZE) {
        if (memcmp(section, "__text", sizeof("__text")) != 0) {
            continue;
        }
        const uint64_t offset = number32(section + 48);
        const uint64_t length = number64(section + 40);
        if (length == 0 || !fits(offset, length, segment->file_size) ||
            number64(section + 32) != segment->address + offset ||
            (number32(section + 64) & INSTRUCTIONS) == 0) {
            return false;
        }
        layout->text_address = segment->address;
        layout->code_offset = offset;
        layout->code_size = length;
        return true;
    }
    return false;
}

static bool read_segment(const uint8_t *command, uint32_t length, size_t file_size, struct program_layout *layout)
{
    if (length < SEGMENT_SIZE || layout->segment_count == MAX_SEGMENTS) {
        return false;
    }
    const uint32_t sections = number32(command + 64);
    const uint32_t protection = number32(command + 60);
    if (length != SEGMENT_SIZE + (uint64_t)sections * SECTION_SIZE || protection > 7 ||
        protection == (PROT_WRITE | PROT_EXEC) || protection == (PROT_READ | PROT_WRITE | PROT_EXEC)) {
        return false;
    }

    const uint8_t *name = command + 8;
    const bool is_zero = memcmp(name, "__PAGEZERO", sizeof("__PAGEZERO")) == 0;
    const bool is_linkedit = memcmp(name, "__LINKEDIT", sizeof("__LINKEDIT")) == 0;
    struct program_segment segment = {
        .address = number64(command + 24),
        .size = number64(command + 32),
        .file_offset = number64(command + 40),
        .file_size = number64(command + 48),
        .protection = (int)protection,
        .mapped = !is_zero && !is_linkedit,
    };
    if (segment.size == 0 || !fits(segment.address, segment.size, UINT64_MAX) ||
        !fits(segment.file_offset, segment.file_size, file_size) || segment.file_size > segment.size) {
        return false;
    }
    if (is_zero && (sections != 0 || protection != 0 || segment.address != 0 || segment.file_size != 0)) {
        return false;
    }
    if (is_linkedit && (sections != 0 || protection != PROT_READ)) {
        return false;
    }
    if (segment.mapped && (protection & PROT_READ) == 0) {
        return false;
    }
    if (memcmp(name, "__TEXT", sizeof("__TEXT")) == 0 &&
        !read_text(command + SEGMENT_SIZE, sections, &segment, layout)) {
        return false;
    }
    if (memcmp(name, "__DATA_CONST", sizeof("__DATA_CONST")) == 0) {
        segment.protection = PROT_READ;
    }
    layout->segments[layout->segment_count++] = segment;
    return true;
}

static bool command_bytes(const uint8_t *fields, struct macho_bytes bytes, struct macho_bytes *result)
{
    const uint32_t offset = number32(fields);
    const uint32_t size = number32(fields + 4);
    if (!fits(offset, size, bytes.size)) {
        return false;
    }
    *result = (struct macho_bytes){bytes.data + offset, size};
    return true;
}

static bool read_dyld_info(const uint8_t *command, uint32_t length, struct macho_bytes bytes,
    struct program_layout *layout)
{
    if (length != 48 || layout->has_dyld_info || number32(command + 28) != 0) {
        return false;
    }
    layout->has_dyld_info = true;
    return command_bytes(command + 8, bytes, &layout->rebase) &&
        command_bytes(command + 16, bytes, &layout->bind) &&
        command_bytes(command + 32, bytes, &layout->lazy);
}

static bool read_library(const uint8_t *command, uint32_t length, struct program_layout *layout)
{
    if (length < 24 || layout->library_count == MAX_LIBRARIES) {
        return false;
    }
    const uint32_t offset = number32(command + 8);
    if (offset < 24 || offset >= length || command[offset] == 0 ||
        memchr(command + offset, 0, length - offset) == NULL) {
        return false;
    }
    layout->libraries[layout->library_count++] = (const char *)(command + offset);
    return true;
}

static bool read_program(struct macho_bytes bytes, struct program_layout *layout)
{
    if (bytes.size < MACHO_HEADER_SIZE || number32(bytes.data) != ARM64_MAGIC ||
        number32(bytes.data + 4) != ARM64 || number32(bytes.data + 8) != 0 ||
        number32(bytes.data + 12) != EXECUTABLE) {
        return false;
    }
    const uint32_t count = number32(bytes.data + 16);
    const uint32_t command_size = number32(bytes.data + 20);
    if (!fits(MACHO_HEADER_SIZE, command_size, bytes.size)) {
        return false;
    }
    const uint8_t *command = bytes.data + MACHO_HEADER_SIZE;
    size_t remaining = command_size;
    for (uint32_t i = 0; i < count; ++i) {
        if (remaining < 8) {
            return false;
        }
        const uint32_t kind = number32(command);
        const uint32_t length = number32(command + 4);
        if (length < 8 || length > remaining || (length & 7) != 0) {
            return false;
        }
        switch (kind) {
            case LC_SEGMENT_64:
                if (!read_segment(command, length, bytes.size, layout)) {
                    return false;
                }
                break;
            case LC_DYLD_INFO_ONLY:
                if (!read_dyld_info(command, length, bytes, layout)) {
                    return false;
                }
                break;
            case LC_LOAD_DYLIB:
                if (!read_library(command, length, layout)) {
                    return false;
                }
                break;
            case LC_MAIN:
                if (length != 24 || layout->entry_offset != 0 || number64(command + 16) != 0) {
                    return false;
                }
                layout->entry_offset = number64(command + 8);
                break;
            case LC_BUILD_VERSION:
                layout->macos = length >= 24 && number32(command + 8) == MACOS;
                break;
            case LC_SYMTAB:
            case LC_DYSYMTAB:
            case LC_LOAD_DYLINKER:
            case LC_UUID:
            case LC_CODE_SIGNATURE:
            case LC_FUNCTION_STARTS:
            case LC_SOURCE_VERSION:
            case LC_DATA_IN_CODE:
                break;
            default:
                return false;
        }
        remaining -= length;
        command += length;
    }
    return remaining == 0 && layout->macos && layout->has_dyld_info &&
        layout->code_offset >= MACHO_HEADER_SIZE + (uint64_t)command_size &&
        layout->entry_offset >= layout->code_offset &&
        layout->entry_offset - layout->code_offset < layout->code_size &&
        (layout->entry_offset & 3) == 0;
}

static uint8_t *fixup_slot(void *context, unsigned index, uint64_t offset)
{
    const struct link_context *link = context;
    if (index >= link->layout->segment_count || offset % sizeof(uintptr_t) != 0) {
        return NULL;
    }
    const struct program_segment *segment = &link->layout->segments[index];
    if (!segment->mapped || (segment->protection & PROT_EXEC) != 0 ||
        !fits(offset, sizeof(uintptr_t), segment->size)) {
        return NULL;
    }
    return link->program->base + (segment->address - link->layout->text_address) + offset;
}

static uintptr_t rebase_pointer(void *context, uintptr_t original)
{
    const struct link_context *link = context;
    for (unsigned i = 0; i < link->layout->segment_count; ++i) {
        const struct program_segment *segment = &link->layout->segments[i];
        if (segment->mapped && original >= segment->address && original - segment->address < segment->size) {
            return (uintptr_t)link->program->base + (original - link->layout->text_address);
        }
    }
    return 0;
}

static uintptr_t resolve_import(void *context, unsigned ordinal, const char *symbol)
{
    const struct link_context *link = context;
    return ordinal <= link->layout->library_count ? link->resolve(link->layout->libraries[ordinal - 1], symbol) : 0;
}

static bool mapped_size(const struct program_layout *layout, uint64_t page_size, size_t *image_size)
{
    uint64_t end = layout->text_address;
    for (unsigned i = 0; i < layout->segment_count; ++i) {
        const struct program_segment *segment = &layout->segments[i];
        if (!segment->mapped) {
            continue;
        }
        if (segment->address < end || segment->address % page_size != 0 || segment->size % page_size != 0) {
            return false;
        }
        end = segment->address + segment->size;
    }
    const uint64_t size = end - layout->text_address;
    if (size == 0 || size > MAX_PROGRAM_SIZE) {
        return false;
    }
    *image_size = (size_t)size;
    return true;
}

static struct macho_error finish_program(struct macho_bytes bytes, const struct program_layout *layout,
    macho_import_resolver resolve, struct macho_program *program)
{
    for (unsigned i = 0; i < layout->segment_count; ++i) {
        const struct program_segment *segment = &layout->segments[i];
        if (segment->mapped) {
            uint8_t *memory = program->base + (segment->address - layout->text_address);
            if (mprotect(memory, segment->size, PROT_READ | PROT_WRITE) != 0) {
                return (struct macho_error){"Mach-O 段 RW", errno};
            }
            memcpy(memory, bytes.data + segment->file_offset, segment->file_size);
        }
    }

    struct link_context context = {layout, program, resolve};
    const struct macho_fixup_target target = {&context, fixup_slot, rebase_pointer, resolve_import};
    if (!macho_rebase_pointers(layout->rebase, &target)) {
        return (struct macho_error){.stage = "Mach-O rebase"};
    }
    if (!macho_bind_imports(layout->bind, &target, false) || !macho_bind_imports(layout->lazy, &target, true)) {
        return (struct macho_error){.stage = "Mach-O 符号绑定"};
    }

    for (unsigned i = 0; i < layout->segment_count; ++i) {
        const struct program_segment *segment = &layout->segments[i];
        if (segment->mapped) {
            uint8_t *memory = program->base + (segment->address - layout->text_address);
            if (mprotect(memory, segment->size, segment->protection) != 0) {
                return (struct macho_error){"Mach-O 段权限", errno};
            }
            if ((segment->protection & PROT_EXEC) != 0) {
                __builtin___clear_cache((char *)memory, (char *)memory + segment->file_size);
            }
        }
    }
    program->entry = (uintptr_t)program->base + layout->entry_offset;
    program->code_start = (uintptr_t)program->base + layout->code_offset;
    program->code_size = layout->code_size;
    return (struct macho_error){0};
}

struct macho_error macho_open_program(struct macho_bytes bytes, macho_import_resolver resolve,
    struct macho_program *program)
{
    struct program_layout layout = {0};
    const long page_size = sysconf(_SC_PAGESIZE);
    size_t size;
    if (!read_program(bytes, &layout) || page_size <= 0 || !mapped_size(&layout, (uint64_t)page_size, &size)) {
        return (struct macho_error){.stage = "Mach-O 程序布局"};
    }
    void *memory = mmap(NULL, size, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (memory == MAP_FAILED) {
        return (struct macho_error){"Mach-O mmap", errno};
    }
    struct macho_program mapped = {.base = memory, .size = size};
    const struct macho_error error = finish_program(bytes, &layout, resolve, &mapped);
    if (error.stage != NULL) {
        macho_close_program(&mapped);
        return error;
    }
    *program = mapped;
    return error;
}

bool macho_program_has_code(const struct macho_program *program, uintptr_t address)
{
    return program->base != NULL && (address & 3) == 0 && address >= program->code_start &&
        address - program->code_start < program->code_size;
}

void macho_close_program(struct macho_program *program)
{
    if (program->base != NULL) {
        munmap(program->base, program->size);
        *program = (struct macho_program){0};
    }
}
