#include "runner.h"
#include "runtime/macho_loader.h"

#include <string.h>

struct fixture_result fixture_run(const uint8_t *image, size_t image_size)
{
    struct macho_image fixture;
    const struct macho_error result = macho_load_image(image, image_size, MACHO_EXECUTABLE, &fixture);
    if (result.stage != NULL) {
        return (struct fixture_result){.stage = result.stage, .error_number = result.error_number};
    }

    typedef uint32_t (*fixture_entry)(uint32_t, uint32_t, uint32_t);
    const fixture_entry entry = (fixture_entry)fixture.entry_address;
    const uint32_t value = entry(6, 7, 0);
    const uint32_t second_value = entry(3, 5, 2);
    const int error = macho_unmap_image(&fixture);
    if (error != 0) {
        return (struct fixture_result){.stage = "munmap", .error_number = error};
    }

    if (value != 42 || second_value != 17) {
        return (struct fixture_result){.stage = "返回值校验", .value = value};
    }
    return (struct fixture_result){.stage = "ok", .value = value};
}

struct fixture_result fixture_run_counter(const uint8_t *image, size_t image_size)
{
    struct macho_image fixture;
    struct macho_error result = macho_load_image(image, image_size, MACHO_EXECUTABLE_WITH_DATA, &fixture);
    if (result.stage != NULL) {
        return (struct fixture_result){.stage = result.stage, .error_number = result.error_number};
    }

    typedef uint32_t (*counter_entry)(void);
    const counter_entry entry = (counter_entry)fixture.entry_address;
    const uint32_t first = entry();
    const uint32_t second = entry();
    int error = macho_unmap_image(&fixture);
    if (error != 0) {
        return (struct fixture_result){.stage = "munmap", .error_number = error};
    }

    result = macho_load_image(image, image_size, MACHO_EXECUTABLE_WITH_DATA, &fixture);
    if (result.stage != NULL) {
        return (struct fixture_result){.stage = result.stage, .error_number = result.error_number};
    }
    const uint32_t reloaded = ((counter_entry)fixture.entry_address)();
    error = macho_unmap_image(&fixture);
    if (error != 0) {
        return (struct fixture_result){.stage = "munmap", .error_number = error};
    }

    return (struct fixture_result){
        .stage = (first == 41 && second == 42 && reloaded == 41) ? "ok" : "计数器返回值校验",
        .value = first,
        .second_value = second,
        .reloaded_value = reloaded,
    };
}

static struct fixture_result link_and_run(const struct macho_image *client,
    const struct macho_image *library)
{
    const struct macho_error bound = macho_bind_library(client, library);
    if (bound.stage != NULL) {
        return (struct fixture_result){.stage = bound.stage, .error_number = bound.error_number};
    }

    typedef uint32_t (*linked_entry)(uint32_t, uint32_t);
    const linked_entry entry = (linked_entry)client->entry_address;
    const uint32_t first = entry(19, 23);
    const uint32_t second = entry(7, 4);
    return (struct fixture_result){
        .stage = (first == 42 && second == 11) ? "ok" : "dylib 返回值校验",
        .value = first,
        .second_value = second,
    };
}

struct fixture_result fixture_run_linked(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size)
{
    struct macho_image client;
    struct macho_error loaded = macho_load_image(image, image_size, MACHO_DYLIB_CLIENT, &client);
    if (loaded.stage != NULL) {
        return (struct fixture_result){.stage = loaded.stage, .error_number = loaded.error_number};
    }

    struct macho_image library;
    loaded = macho_load_image(dylib, dylib_size, MACHO_DYLIB, &library);
    struct fixture_result result = {.stage = loaded.stage, .error_number = loaded.error_number};
    if (loaded.stage == NULL) {
        result = link_and_run(&client, &library);
        const int error = macho_unmap_image(&library);
        if (error != 0 && strcmp(result.stage, "ok") == 0) {
            result = (struct fixture_result){.stage = "munmap dylib", .error_number = error};
        }
    }
    const int error = macho_unmap_image(&client);
    if (error != 0 && strcmp(result.stage, "ok") == 0) {
        result = (struct fixture_result){.stage = "munmap", .error_number = error};
    }
    return result;
}

typedef bool (*bridge_installer)(const struct macho_exports *, void *);

static struct macho_error activate_bridge_library(const struct macho_image *client,
    const struct macho_image *library, bridge_installer install)
{
    if (!install(&library->exports, library->data + (size_t)library->data_offset)) {
        return (struct macho_error){.stage = "Darwin 调用桥"};
    }
    int error = macho_seal_data(library);
    if (error != 0) {
        return (struct macho_error){.stage = "mprotect 调用桥", .error_number = error};
    }
    error = macho_seal_text(library);
    if (error != 0) {
        return (struct macho_error){.stage = "mprotect RX", .error_number = error};
    }
    return macho_bind_library(client, library);
}

static struct macho_error load_bridge_client(struct macho_bytes executable_image,
    struct macho_bytes library_image, struct macho_image *client, struct macho_image *library,
    bridge_installer install)
{
    struct macho_error result = macho_load_image(executable_image.data, executable_image.size,
        MACHO_DYLIB_CLIENT, client);
    if (result.stage != NULL) {
        return result;
    }
    result = macho_load_image(library_image.data, library_image.size, MACHO_BRIDGE_DYLIB, library);
    if (result.stage == NULL) {
        result = activate_bridge_library(client, library, install);
        if (result.stage == NULL) {
            return result;
        }
        macho_unmap_image(library);
    }
    macho_unmap_image(client);
    return result;
}

static int unmap_bridge_client(const struct macho_image *client, const struct macho_image *library)
{
    const int library_error = macho_unmap_image(library);
    const int client_error = macho_unmap_image(client);
    return library_error != 0 ? library_error : client_error;
}

struct fixture_cli_result fixture_run_cli(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size, const char *argument, size_t argument_size)
{
    if (argument == NULL || argument_size > FIXTURE_CLI_MAX_ARGUMENT ||
        strnlen(argument, argument_size + 1) != argument_size) {
        return (struct fixture_cli_result){.stage = "CLI 参数"};
    }

    struct macho_image client;
    struct macho_image library;
    const struct macho_error loaded = load_bridge_client((struct macho_bytes){image, image_size},
        (struct macho_bytes){dylib, dylib_size}, &client, &library, fixture_cli_patch_write);
    if (loaded.stage != NULL) {
        return (struct fixture_cli_result){.stage = loaded.stage, .error_number = loaded.error_number};
    }

    struct fixture_cli_result result = fixture_cli_call(client.entry_address, argument, argument_size);
    const int error = unmap_bridge_client(&client, &library);
    if (error != 0 && strcmp(result.stage, "ok") == 0) {
        result.stage = "munmap";
        result.error_number = error;
    }
    return result;
}

struct fixture_mach_result fixture_run_mach(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size)
{
    struct macho_image client;
    struct macho_image library;
    const struct macho_error loaded = load_bridge_client((struct macho_bytes){image, image_size},
        (struct macho_bytes){dylib, dylib_size}, &client, &library, fixture_mach_patch);
    if (loaded.stage != NULL) {
        return (struct fixture_mach_result){.stage = loaded.stage, .error_number = loaded.error_number};
    }

    struct fixture_mach_result result = fixture_mach_call(client.entry_address);
    const int error = unmap_bridge_client(&client, &library);
    if (error != 0 && strcmp(result.stage, "ok") == 0) {
        result.stage = "munmap";
        result.error_number = error;
    }
    return result;
}

struct fixture_gui_result fixture_run_gui(const uint8_t *image, size_t image_size,
    const uint8_t *dylib, size_t dylib_size, int32_t x, int32_t y)
{
    if (x < 0 || x >= FIXTURE_GUI_WIDTH || y < 0 || y >= FIXTURE_GUI_HEIGHT) {
        return (struct fixture_gui_result){.stage = "Core Graphics 输入坐标"};
    }

    struct macho_image client;
    struct macho_image library;
    const struct macho_error loaded = load_bridge_client((struct macho_bytes){image, image_size},
        (struct macho_bytes){dylib, dylib_size}, &client, &library, fixture_gui_install);
    if (loaded.stage != NULL) {
        return (struct fixture_gui_result){.stage = loaded.stage, .error_number = loaded.error_number};
    }

    struct fixture_gui_result result = fixture_gui_call(client.entry_address, x, y);
    const int error = unmap_bridge_client(&client, &library);
    if (error != 0 && strcmp(result.stage, "ok") == 0) {
        result.stage = "munmap";
        result.error_number = error;
    }
    return result;
}
