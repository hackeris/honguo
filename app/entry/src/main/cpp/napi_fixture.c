#include "fixture_runner.h"

#include <napi/native_api.h>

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

static napi_value init(napi_env env, napi_value exports)
{
    const napi_property_descriptor fixture_exports[] = {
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
    };
    if (napi_define_properties(env, exports,
        sizeof(fixture_exports) / sizeof(fixture_exports[0]), fixture_exports) != napi_ok) {
        napi_throw_error(env, NULL, "Could not register fixture runner");
        return NULL;
    }
    return exports;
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
