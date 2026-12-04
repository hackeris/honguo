#include "fixtures/runner.h"
#include "napi_cocoa.h"
#include "napi_darling.h"
#include "napi_memory_probe.h"

#include <napi/native_api.h>
#include <stdlib.h>

extern const uint8_t darwin_fixture_begin[];
extern const uint8_t darwin_fixture_end[];
extern const uint8_t darwin_counter_begin[];
extern const uint8_t darwin_counter_end[];
extern const uint8_t darwin_dylib_begin[];
extern const uint8_t darwin_dylib_end[];
extern const uint8_t darwin_client_begin[];
extern const uint8_t darwin_client_end[];
extern const uint8_t darwin_cli_io_begin[];
extern const uint8_t darwin_cli_io_end[];
extern const uint8_t darwin_cli_echo_begin[];
extern const uint8_t darwin_cli_echo_end[];
extern const uint8_t darwin_mach_kernel_begin[];
extern const uint8_t darwin_mach_kernel_end[];
extern const uint8_t darwin_mach_client_begin[];
extern const uint8_t darwin_mach_client_end[];
extern const uint8_t darwin_gui_coregraphics_begin[];
extern const uint8_t darwin_gui_coregraphics_end[];
extern const uint8_t darwin_gui_client_begin[];
extern const uint8_t darwin_gui_client_end[];

static napi_value to_napi_result(napi_env env, struct fixture_result result)
{
    napi_value output;
    napi_value stage;
    napi_value value;
    napi_value second_value;
    napi_value reloaded_value;
    napi_value error_number;
    if (napi_create_object(env, &output) != napi_ok ||
        napi_create_string_utf8(env, result.stage, NAPI_AUTO_LENGTH, &stage) != napi_ok ||
        napi_create_uint32(env, result.value, &value) != napi_ok ||
        napi_create_uint32(env, result.second_value, &second_value) != napi_ok ||
        napi_create_uint32(env, result.reloaded_value, &reloaded_value) != napi_ok ||
        napi_create_int32(env, result.error_number, &error_number) != napi_ok ||
        napi_set_named_property(env, output, "stage", stage) != napi_ok ||
        napi_set_named_property(env, output, "value", value) != napi_ok ||
        napi_set_named_property(env, output, "secondValue", second_value) != napi_ok ||
        napi_set_named_property(env, output, "reloadedValue", reloaded_value) != napi_ok ||
        napi_set_named_property(env, output, "errno", error_number) != napi_ok) {
        napi_throw_error(env, NULL, "Could not create fixture result");
        return NULL;
    }
    return output;
}

static napi_value run_built_in_fixture(napi_env env, napi_callback_info info)
{
    (void)info;
    const size_t size = (uintptr_t)darwin_fixture_end - (uintptr_t)darwin_fixture_begin;
    return to_napi_result(env, fixture_run(darwin_fixture_begin, size));
}

static napi_value run_built_in_counter(napi_env env, napi_callback_info info)
{
    (void)info;
    const size_t size = (uintptr_t)darwin_counter_end - (uintptr_t)darwin_counter_begin;
    return to_napi_result(env, fixture_run_counter(darwin_counter_begin, size));
}

static napi_value run_built_in_linked(napi_env env, napi_callback_info info)
{
    (void)info;
    const size_t client_size = (uintptr_t)darwin_client_end - (uintptr_t)darwin_client_begin;
    const size_t dylib_size = (uintptr_t)darwin_dylib_end - (uintptr_t)darwin_dylib_begin;
    return to_napi_result(env,
        fixture_run_linked(darwin_client_begin, client_size, darwin_dylib_begin, dylib_size));
}

static napi_value run_built_in_cli(napi_env env, napi_callback_info info)
{
    char argument[FIXTURE_CLI_MAX_ARGUMENT + 1];
    size_t count = 1;
    napi_value input;
    size_t length;
    struct fixture_cli_result result = {.stage = "CLI 参数"};
    if (napi_get_cb_info(env, info, &count, &input, NULL, NULL) == napi_ok && count == 1 &&
        napi_get_value_string_utf8(env, input, NULL, 0, &length) == napi_ok &&
        length <= FIXTURE_CLI_MAX_ARGUMENT &&
        napi_get_value_string_utf8(env, input, argument, sizeof(argument), &length) == napi_ok) {
        const size_t client_size = (uintptr_t)darwin_cli_echo_end - (uintptr_t)darwin_cli_echo_begin;
        const size_t dylib_size = (uintptr_t)darwin_cli_io_end - (uintptr_t)darwin_cli_io_begin;
        result = fixture_run_cli(darwin_cli_echo_begin, client_size, darwin_cli_io_begin, dylib_size,
            argument, length);
    }

    napi_value output;
    napi_value stage;
    napi_value error_number;
    napi_value exit_code;
    napi_value stdout_value;
    if (napi_create_object(env, &output) != napi_ok ||
        napi_create_string_utf8(env, result.stage, NAPI_AUTO_LENGTH, &stage) != napi_ok ||
        napi_create_int32(env, result.error_number, &error_number) != napi_ok ||
        napi_create_int32(env, result.exit_code, &exit_code) != napi_ok ||
        napi_create_string_utf8(env, result.output, result.output_size, &stdout_value) != napi_ok ||
        napi_set_named_property(env, output, "stage", stage) != napi_ok ||
        napi_set_named_property(env, output, "errno", error_number) != napi_ok ||
        napi_set_named_property(env, output, "exitCode", exit_code) != napi_ok ||
        napi_set_named_property(env, output, "stdout", stdout_value) != napi_ok) {
        napi_throw_error(env, NULL, "Could not create CLI result");
        return NULL;
    }
    return output;
}

struct mach_work {
    napi_async_work work;
    napi_deferred deferred;
    struct fixture_mach_result result;
};

static void execute_mach(napi_env env, void *data)
{
    (void)env;
    struct mach_work *job = data;
    const size_t client_size = (uintptr_t)darwin_mach_client_end - (uintptr_t)darwin_mach_client_begin;
    const size_t dylib_size = (uintptr_t)darwin_mach_kernel_end - (uintptr_t)darwin_mach_kernel_begin;
    job->result = fixture_run_mach(darwin_mach_client_begin, client_size, darwin_mach_kernel_begin, dylib_size);
}

static void finish_mach(napi_env env, napi_status status, void *data)
{
    struct mach_work *job = data;
    const struct fixture_mach_result result = status == napi_ok ? job->result :
        (struct fixture_mach_result){.stage = "Mach worker"};
    napi_value output;
    napi_value stage;
    napi_value error_number;
    napi_value parent;
    napi_value child;
    napi_value value;
    if (napi_create_object(env, &output) == napi_ok &&
        napi_create_string_utf8(env, result.stage, NAPI_AUTO_LENGTH, &stage) == napi_ok &&
        napi_create_int32(env, result.error_number, &error_number) == napi_ok &&
        napi_create_int32(env, result.parent_pid, &parent) == napi_ok &&
        napi_create_int32(env, result.child_pid, &child) == napi_ok &&
        napi_create_uint32(env, result.value, &value) == napi_ok &&
        napi_set_named_property(env, output, "stage", stage) == napi_ok &&
        napi_set_named_property(env, output, "errorCode", error_number) == napi_ok &&
        napi_set_named_property(env, output, "parentPid", parent) == napi_ok &&
        napi_set_named_property(env, output, "childPid", child) == napi_ok &&
        napi_set_named_property(env, output, "value", value) == napi_ok) {
        napi_resolve_deferred(env, job->deferred, output);
    } else {
        napi_value error;
        if (napi_create_string_utf8(env, "Could not create Mach result", NAPI_AUTO_LENGTH, &error) == napi_ok) {
            napi_reject_deferred(env, job->deferred, error);
        }
    }
    napi_delete_async_work(env, job->work);
    free(job);
}

static napi_value run_built_in_mach(napi_env env, napi_callback_info info)
{
    (void)info;
    struct mach_work *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        napi_throw_error(env, NULL, "Could not allocate Mach work");
        return NULL;
    }
    napi_value name;
    napi_value promise;
    if (napi_create_string_utf8(env, "Darwin Mach fixture", NAPI_AUTO_LENGTH, &name) != napi_ok ||
        napi_create_promise(env, &job->deferred, &promise) != napi_ok ||
        napi_create_async_work(env, NULL, name, execute_mach, finish_mach, job, &job->work) != napi_ok ||
        napi_queue_async_work(env, job->work) != napi_ok) {
        if (job->work != NULL) {
            napi_delete_async_work(env, job->work);
        }
        free(job);
        napi_throw_error(env, NULL, "Could not schedule Mach work");
        return NULL;
    }
    return promise;
}

static napi_value run_built_in_gui(napi_env env, napi_callback_info info)
{
    size_t count = 2;
    napi_value args[2];
    int32_t x;
    int32_t y;
    struct fixture_gui_result result = {.stage = "图形样例参数"};
    if (napi_get_cb_info(env, info, &count, args, NULL, NULL) == napi_ok && count == 2 &&
        napi_get_value_int32(env, args[0], &x) == napi_ok && napi_get_value_int32(env, args[1], &y) == napi_ok) {
        const size_t client_size = (uintptr_t)darwin_gui_client_end - (uintptr_t)darwin_gui_client_begin;
        const size_t dylib_size = (uintptr_t)darwin_gui_coregraphics_end - (uintptr_t)darwin_gui_coregraphics_begin;
        result = fixture_run_gui(darwin_gui_client_begin, client_size, darwin_gui_coregraphics_begin,
            dylib_size, x, y);
    }

    napi_value output;
    napi_value stage;
    napi_value error_number;
    napi_value rect_x;
    napi_value rect_y;
    napi_value width;
    napi_value height;
    if (napi_create_object(env, &output) != napi_ok ||
        napi_create_string_utf8(env, result.stage, NAPI_AUTO_LENGTH, &stage) != napi_ok ||
        napi_create_int32(env, result.error_number, &error_number) != napi_ok ||
        napi_create_double(env, result.rect.x, &rect_x) != napi_ok ||
        napi_create_double(env, result.rect.y, &rect_y) != napi_ok ||
        napi_create_double(env, result.rect.width, &width) != napi_ok ||
        napi_create_double(env, result.rect.height, &height) != napi_ok ||
        napi_set_named_property(env, output, "stage", stage) != napi_ok ||
        napi_set_named_property(env, output, "errno", error_number) != napi_ok ||
        napi_set_named_property(env, output, "x", rect_x) != napi_ok ||
        napi_set_named_property(env, output, "y", rect_y) != napi_ok ||
        napi_set_named_property(env, output, "width", width) != napi_ok ||
        napi_set_named_property(env, output, "height", height) != napi_ok) {
        napi_throw_error(env, NULL, "Could not create graphics result");
        return NULL;
    }
    return output;
}

static napi_value init(napi_env env, napi_value exports)
{
    const napi_property_descriptor macho_exports[] = {
        {
            .utf8name = "runBuiltInFixture",
            .method = run_built_in_fixture,
            .attributes = napi_default,
        },
        {
            .utf8name = "runBuiltInCounter",
            .method = run_built_in_counter,
            .attributes = napi_default,
        },
        {
            .utf8name = "runBuiltInLinked",
            .method = run_built_in_linked,
            .attributes = napi_default,
        },
        {
            .utf8name = "runBuiltInCli",
            .method = run_built_in_cli,
            .attributes = napi_default,
        },
        {
            .utf8name = "runBuiltInMach",
            .method = run_built_in_mach,
            .attributes = napi_default,
        },
        {
            .utf8name = "runBuiltInGui",
            .method = run_built_in_gui,
            .attributes = napi_default,
        },
    };
    if (napi_define_properties(env, exports,
        sizeof(macho_exports) / sizeof(macho_exports[0]), macho_exports) != napi_ok) {
        napi_throw_error(env, NULL, "Could not register fixture runner");
        return NULL;
    }
    if (register_memory_probe(env, exports) == NULL || register_darling_boot(env, exports) == NULL) {
        return NULL;
    }
    return register_cocoa(env, exports);
}

static napi_module module = {
    .nm_version = 1,
    .nm_register_func = init,
    .nm_modname = "darwin_fixture",
};

__attribute__((constructor)) static void register_fixture(void)
{
    napi_module_register(&module);
}
