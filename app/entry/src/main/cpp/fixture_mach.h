#ifndef DARWIN_FIXTURE_MACH_H
#define DARWIN_FIXTURE_MACH_H

#include "fixture_binding.h"
#include "fixture_runner.h"

bool fixture_mach_patch(const struct fixture_exports *library, void *message_slot);
struct fixture_mach_result fixture_mach_call(uintptr_t entry);

#endif
