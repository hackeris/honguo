#ifndef DARWIN_FIXTURE_RUNNER_H
#define DARWIN_FIXTURE_RUNNER_H

#include <stddef.h>
#include <stdint.h>

struct fixture_result {
    const char *stage;
    uint32_t value;
    uint32_t second_value;
    uint32_t reloaded_value;
    int error_number;
};

#define FIXTURE_CLI_MAX_ARGUMENT 256

struct fixture_cli_result {
    const char *stage;
    int error_number;
    int exit_code;
    size_t output_size;
    char output[FIXTURE_CLI_MAX_ARGUMENT + 1];
};

struct fixture_mach_result {
    const char *stage;
    int error_number;
    int32_t parent_pid;
    int32_t child_pid;
    uint32_t value;
};

enum {
    FIXTURE_GUI_WIDTH = 240,
    FIXTURE_GUI_HEIGHT = 128,
};

struct fixture_gui_rect {
    double x;
    double y;
    double width;
    double height;
};

struct fixture_gui_result {
    const char *stage;
    int error_number;
    struct fixture_gui_rect rect;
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
