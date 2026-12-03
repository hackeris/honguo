#include "macho_binding.h"

#include <string.h>

enum {
    BIND_DONE = 0x00,
    BIND_SET_DYLIB_ORDINAL_IMM = 0x10,
    BIND_SET_SYMBOL_TRAILING_FLAGS_IMM = 0x40,
    BIND_SET_TYPE_IMM = 0x50,
    BIND_SET_SEGMENT_AND_OFFSET_ULEB = 0x70,
    BIND_DO_BIND = 0x90,
    BIND_TYPE_POINTER = 1,
};

bool macho_read_uleb(const uint8_t **cursor, const uint8_t *end, uint64_t *value)
{
    uint64_t decoded = 0;
    for (unsigned shift = 0; *cursor < end && shift <= 63; shift += 7) {
        const uint8_t byte = *(*cursor)++;
        const uint64_t bits = byte & 0x7f;
        if (shift == 63 && bits > 1) {
            return false;
        }
        decoded |= bits << shift;
        if ((byte & 0x80) == 0) {
            *value = decoded;
            return true;
        }
    }
    return false;
}

static bool read_string(const uint8_t **cursor, const uint8_t *end, const char **value)
{
    const uint8_t *terminator = memchr(*cursor, 0, (size_t)(end - *cursor));
    if (terminator == NULL || terminator == *cursor) {
        return false;
    }
    *value = (const char *)*cursor;
    *cursor = terminator + 1;
    return true;
}

static bool find_export(struct macho_bytes trie, const char *symbol, uint64_t *offset)
{
    uint64_t node = 0;
    while (node < trie.size) {
        const uint8_t *cursor = trie.data + (size_t)node;
        const uint8_t *end = trie.data + trie.size;
        uint64_t terminal_size;
        if (!macho_read_uleb(&cursor, end, &terminal_size) || terminal_size > (uint64_t)(end - cursor)) {
            return false;
        }
        const uint8_t *children = cursor + (size_t)terminal_size;
        if (*symbol == '\0') {
            uint64_t flags;
            return macho_read_uleb(&cursor, children, &flags) && flags == 0 &&
                macho_read_uleb(&cursor, children, offset) && cursor == children;
        }
        if (children == end) {
            return false;
        }

        cursor = children;
        const uint8_t child_count = *cursor++;
        node = trie.size;
        for (uint8_t i = 0; i < child_count; ++i) {
            const char *label;
            uint64_t child;
            if (!read_string(&cursor, end, &label) || !macho_read_uleb(&cursor, end, &child)) {
                return false;
            }
            const size_t length = strlen(label);
            if (strncmp(symbol, label, length) == 0) {
                symbol += length;
                node = child;
                break;
            }
        }
    }
    return false;
}

uint8_t *macho_find_code_export(const struct macho_exports *library, const char *symbol)
{
    uint64_t offset;
    if (!find_export(library->trie, symbol, &offset) ||
        offset < library->code_offset || offset - library->code_offset >= library->code_size ||
        (offset & 3) != 0) {
        return NULL;
    }
    return library->base + (size_t)offset;
}

bool macho_patch_trap(const struct macho_exports *library, const char *trap_name,
    const char *trampoline_name, void *handler_slot, uintptr_t handler)
{
    uint8_t *trap = macho_find_code_export(library, trap_name);
    const uint8_t *trampoline = macho_find_code_export(library, trampoline_name);
    if (trap == NULL || trampoline == NULL) {
        return false;
    }

    uint32_t instruction;
    memcpy(&instruction, trap, sizeof(instruction));
    const ptrdiff_t displacement = trampoline - trap;
    const ptrdiff_t reach = (ptrdiff_t)1 << 27;
    if (instruction != UINT32_C(0xd4001001) || displacement == 0 || displacement % 4 != 0 ||
        displacement < -reach || displacement >= reach) {
        return false;
    }

    memcpy(handler_slot, &handler, sizeof(handler));
    const uint32_t branch = UINT32_C(0x14000000) | ((uint32_t)(displacement / 4) & UINT32_C(0x03ffffff));
    memcpy(trap, &branch, sizeof(branch));
    return true;
}

bool macho_bind_pointer(struct macho_bytes stream, uint32_t segment_index,
    uint64_t segment_offset, void *slot, const struct macho_exports *library)
{
    if (stream.size == 0 || library->trie.size == 0) {
        return false;
    }

    const uint8_t *cursor = stream.data;
    const uint8_t *end = cursor + stream.size;
    const char *symbol = NULL;
    uint64_t offset = 0;
    uint32_t segment = UINT32_MAX;
    uint8_t ordinal = 0;
    uint8_t type = 0;
    uintptr_t address = 0;
    while (cursor < end) {
        const uint8_t opcode = *cursor++;
        const uint8_t immediate = opcode & 0x0f;
        switch (opcode & 0xf0) {
            case BIND_SET_DYLIB_ORDINAL_IMM:
                ordinal = immediate;
                break;
            case BIND_SET_SYMBOL_TRAILING_FLAGS_IMM:
                if (immediate != 0 || !read_string(&cursor, end, &symbol)) {
                    return false;
                }
                break;
            case BIND_SET_TYPE_IMM:
                type = immediate;
                break;
            case BIND_SET_SEGMENT_AND_OFFSET_ULEB:
                segment = immediate;
                if (!macho_read_uleb(&cursor, end, &offset)) {
                    return false;
                }
                break;
            case BIND_DO_BIND:
                if (immediate != 0 || address != 0 || ordinal != 1 || type != BIND_TYPE_POINTER ||
                    segment != segment_index || offset != segment_offset || symbol == NULL) {
                    return false;
                }
                address = (uintptr_t)macho_find_code_export(library, symbol);
                if (address == 0) {
                    return false;
                }
                break;
            case BIND_DONE:
                while (cursor < end && *cursor == BIND_DONE) {
                    ++cursor;
                }
                if (immediate != 0 || cursor != end || address == 0) {
                    return false;
                }
                memcpy(slot, &address, sizeof(address));
                return true;
            default:
                return false;
        }
    }
    return false;
}
