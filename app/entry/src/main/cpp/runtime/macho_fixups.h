#ifndef DARWIN_MACHO_FIXUPS_H
#define DARWIN_MACHO_FIXUPS_H

#include "macho_binding.h"

struct macho_fixup_target {
    void *context;
    uint8_t *(*slot)(void *context, unsigned segment, uint64_t offset);
    uintptr_t (*rebase)(void *context, uintptr_t original);
    uintptr_t (*resolve)(void *context, unsigned ordinal, const char *symbol);
};

bool macho_rebase_pointers(struct macho_bytes stream, const struct macho_fixup_target *target);
bool macho_bind_imports(struct macho_bytes stream, const struct macho_fixup_target *target, bool lazy);

#endif
