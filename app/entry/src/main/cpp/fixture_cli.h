#ifndef DARWIN_FIXTURE_CLI_H
#define DARWIN_FIXTURE_CLI_H

#include "fixture_binding.h"
#include "fixture_runner.h"

bool fixture_cli_patch_write(const struct fixture_exports *library, void *output_slot);
struct fixture_cli_result fixture_cli_call(uintptr_t entry, const char *argument,
    size_t argument_size);

#endif
