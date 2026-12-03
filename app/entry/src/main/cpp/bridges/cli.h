#ifndef DARWIN_FIXTURE_CLI_H
#define DARWIN_FIXTURE_CLI_H

#include "runtime/macho_binding.h"

#define FIXTURE_CLI_MAX_ARGUMENT 256

struct fixture_cli_result {
    const char *stage;
    int error_number;
    int exit_code;
    size_t output_size;
    char output[FIXTURE_CLI_MAX_ARGUMENT + 1];
};

bool fixture_cli_patch_write(const struct macho_exports *library, void *output_slot);
struct fixture_cli_result fixture_cli_call(uintptr_t entry, const char *argument,
    size_t argument_size);

#endif
