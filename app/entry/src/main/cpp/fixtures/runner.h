#ifndef DARWIN_FIXTURE_RUNNER_H
#define DARWIN_FIXTURE_RUNNER_H

#include "bridges/cli.h"
#include "bridges/gui.h"
#include "bridges/mach.h"

#include <stddef.h>
#include <stdint.h>

struct fixture_result {
    const char *stage;
    uint32_t value;
    uint32_t second_value;
    uint32_t reloaded_value;
    int error_number;
};

struct fixture_result fixture_run(const uint8_t *image, size_t image_size);
struct fixture_result fixture_run_counter(const uint8_t *image, size_t image_size);
struct fixture_result fixture_run_linked(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size);
struct fixture_cli_result fixture_run_cli(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size, const char *argument, size_t argument_size);
struct fixture_mach_result fixture_run_mach(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size);
struct fixture_gui_result fixture_run_gui(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size, int32_t x, int32_t y);

#endif
