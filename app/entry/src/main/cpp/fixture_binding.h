#ifndef DARWIN_FIXTURE_BINDING_H
#define DARWIN_FIXTURE_BINDING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct fixture_bytes {
    const uint8_t *data;
    size_t size;
};

struct fixture_exports {
    struct fixture_bytes trie;
    uint8_t *base;
    size_t code_offset;
    size_t code_size;
};

uint8_t *fixture_find_code_export(const struct fixture_exports *library, const char *symbol);
bool fixture_patch_trap(const struct fixture_exports *library, const char *trap_name,
    const char *trampoline_name, void *handler_slot, uintptr_t handler);
bool fixture_bind_pointer(struct fixture_bytes stream, uint32_t segment_index,
    uint64_t segment_offset, void *slot, const struct fixture_exports *library);

#endif
