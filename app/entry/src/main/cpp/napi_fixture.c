#include "fixture_runner.h"

#include <napi/native_api.h>

extern const uint8_t darwin_fixture_begin[];
extern const uint8_t darwin_fixture_end[];

static napi_value run_built_in_fixture(napi_env env, napi_callback_info info)
{
    (void)info;
    const size_t size = (uintptr_t)darwin_fixture_end - (uintptr_t)darwin_fixture_begin;
    const struct fixture_result result = fixture_run(darwin_fixture_begin, size);

    napi_value output;
    napi_value stage;
    napi_value value;
    napi_value error_number;
    if (napi_create_object(env, &output) != napi_ok ||
        napi_create_string_utf8(env, result.stage, NAPI_AUTO_LENGTH, &stage) != napi_ok ||
        napi_create_uint32(env, result.value, &value) != napi_ok ||
        napi_create_int32(env, result.error_number, &error_number) != napi_ok ||
        napi_set_named_property(env, output, "stage", stage) != napi_ok ||
        napi_set_named_property(env, output, "value", value) != napi_ok ||
        napi_set_named_property(env, output, "errno", error_number) != napi_ok) {
        napi_throw_error(env, NULL, "Could not create fixture result");
        return NULL;
    }
    return output;
}

static napi_value init(napi_env env, napi_value exports)
{
    const napi_property_descriptor fixture_export = {
        .utf8name = "runBuiltInFixture",
        .method = run_built_in_fixture,
        .attributes = napi_default,
    };
    if (napi_define_properties(env, exports, 1, &fixture_export) != napi_ok) {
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
