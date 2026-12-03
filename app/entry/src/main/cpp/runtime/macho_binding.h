#ifndef DARWIN_MACHO_BINDING_H
#define DARWIN_MACHO_BINDING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct macho_bytes {
    const uint8_t *data;
    size_t size;
};

struct macho_exports {
    struct macho_bytes trie;
    uint8_t *base;
    size_t code_offset;
    size_t code_size;
};

uint8_t *macho_find_code_export(const struct macho_exports *library, const char *symbol);
bool macho_patch_trap(const struct macho_exports *library, const char *trap_name,
    const char *trampoline_name, void *handler_slot, uintptr_t handler);
bool macho_bind_pointer(struct macho_bytes stream, uint32_t segment_index,
    uint64_t segment_offset, void *slot, const struct macho_exports *library);

bool macho_read_uleb(const uint8_t **cursor, const uint8_t *end, uint64_t *value);

#endif
