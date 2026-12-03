#include "fixture_cli.h"

#include <string.h>

enum {
    DARWIN_WRITE = 4,
    DARWIN_EBADF = 9,
    DARWIN_EFAULT = 14,
    DARWIN_ENOSYS = 78,
};

struct fixture_cli_capture {
    const char *argument;
    size_t argument_size;
    struct fixture_cli_result *result;
};

static _Thread_local struct fixture_cli_capture *current_capture;

static int64_t capture_write(int descriptor, const char *source, size_t length, uint64_t trap)
{
    if (trap != DARWIN_WRITE) {
        return -DARWIN_ENOSYS;
    }
    if (descriptor != 1) {
        return -DARWIN_EBADF;
    }

    struct fixture_cli_capture *capture = current_capture;
    if (capture == NULL || source != capture->argument || length > capture->argument_size ||
        length > sizeof(capture->result->output) - 1 - capture->result->output_size) {
        return -DARWIN_EFAULT;
    }
    struct fixture_cli_result *result = capture->result;
    memcpy(result->output + result->output_size, source, length);
    result->output_size += length;
    result->output[result->output_size] = '\0';
    return (int64_t)length;
}

bool fixture_cli_patch_write(const struct fixture_exports *library, void *output_slot)
{
    uint8_t *trap = fixture_find_code_export(library, "_honguo_write_trap");
    const uint8_t *trampoline = fixture_find_code_export(library, "_honguo_write_trampoline");
    if (trap == NULL || trampoline == NULL) {
        return false;
    }

    uint32_t instruction;
    memcpy(&instruction, trap, sizeof(instruction));
    const ptrdiff_t displacement = trampoline - trap;
    const ptrdiff_t reach = (ptrdiff_t)1 << 27;
    if (instruction != UINT32_C(0xd4001001) || displacement % 4 != 0 ||
        displacement < -reach || displacement >= reach) {
        return false;
    }

    const uintptr_t handler = (uintptr_t)&capture_write;
    memcpy(output_slot, &handler, sizeof(handler));
    const uint32_t branch = UINT32_C(0x14000000) | ((uint32_t)(displacement / 4) & UINT32_C(0x03ffffff));
    memcpy(trap, &branch, sizeof(branch));
    return true;
}

struct fixture_cli_result fixture_cli_call(uintptr_t address, const char *argument,
    size_t argument_size)
{
    struct fixture_cli_result result = {.stage = "ok"};
    struct fixture_cli_capture capture = {argument, argument_size, &result};
    const char *argv[] = {"honguo-echo", argument, NULL};
    const char *envp[] = {NULL};
    typedef int (*cli_entry)(int, const char *const *, const char *const *);

    struct fixture_cli_capture *previous = current_capture;
    current_capture = &capture;
    result.exit_code = ((cli_entry)address)(2, argv, envp);
    current_capture = previous;
    if (result.exit_code == 0 &&
        (result.output_size != argument_size || memcmp(result.output, argument, argument_size) != 0)) {
        result.stage = "CLI stdout 校验";
    }
    return result;
}
