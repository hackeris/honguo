#ifndef DARWIN_FIXTURE_MACH_H
#define DARWIN_FIXTURE_MACH_H

#include "runtime/macho_binding.h"

struct fixture_mach_result {
    const char *stage;
    int error_number;
    int32_t parent_pid;
    int32_t child_pid;
    uint32_t value;
};

bool fixture_mach_patch(const struct macho_exports *library, void *message_slot);
struct fixture_mach_result fixture_mach_call(uintptr_t entry);

#endif
