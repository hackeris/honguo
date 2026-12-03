#include "napi_cocoa.h"

#include "bridges/cocoa.h"

static napi_value result_to_napi(napi_env env, const struct cocoa_window_result *result)
{
    napi_value output;
    if (napi_create_object(env, &output) != napi_ok) {
        return NULL;
    }
    const struct {
        const char *name;
        const char *value;
    } strings[] = {
        {"stage", result->stage},
        {"title", result->title},
        {"detail", result->detail},
    };
    const struct {
        const char *name;
        double value;
    } numbers[] = {
        {"errno", result->error_number},
        {"exitCode", result->exit_code},
        {"x", result->x},
        {"y", result->y},
        {"width", result->width},
        {"height", result->height},
    };
    const struct {
        const char *name;
        bool value;
    } flags[] = {
        {"visible", result->visible},
        {"closable", result->closable},
        {"closeCallback", result->close_callback},
    };
    for (size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); ++i) {
        napi_value value;
        if (napi_create_string_utf8(env, strings[i].value, NAPI_AUTO_LENGTH, &value) != napi_ok ||
            napi_set_named_property(env, output, strings[i].name, value) != napi_ok) {
            return NULL;
        }
    }
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); ++i) {
        napi_value value;
        if (napi_create_double(env, numbers[i].value, &value) != napi_ok ||
            napi_set_named_property(env, output, numbers[i].name, value) != napi_ok) {
            return NULL;
        }
    }
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
        napi_value value;
        if (napi_get_boolean(env, flags[i].value, &value) != napi_ok ||
            napi_set_named_property(env, output, flags[i].name, value) != napi_ok) {
            return NULL;
        }
    }
    return output;
}

static napi_value launch(napi_env env, napi_callback_info info)
{
    size_t count = 1;
    napi_value argument;
    napi_typedarray_type type;
    void *bytes;
    size_t size;
    if (napi_get_cb_info(env, info, &count, &argument, NULL, NULL) != napi_ok || count != 1 ||
        napi_get_typedarray_info(env, argument, &type, &size, &bytes, NULL, NULL) != napi_ok ||
        type != napi_uint8_array || size == 0 || bytes == NULL) {
        napi_throw_type_error(env, NULL, "Expected Mach-O bytes");
        return NULL;
    }
    const struct cocoa_window_result result = cocoa_launch((struct macho_bytes){bytes, size});
    napi_value output = result_to_napi(env, &result);
    if (output == NULL) {
        cocoa_discard();
        napi_throw_error(env, NULL, "Could not create Cocoa launch result");
    }
    return output;
}

static napi_value close_window(napi_env env, napi_callback_info info)
{
    (void)info;
    const struct cocoa_window_result result = cocoa_close_window();
    napi_value output = result_to_napi(env, &result);
    if (output == NULL) {
        napi_throw_error(env, NULL, "Could not create Cocoa close result");
    }
    return output;
}

static napi_value discard(napi_env env, napi_callback_info info)
{
    (void)info;
    cocoa_discard();
    napi_value undefined;
    return napi_get_undefined(env, &undefined) == napi_ok ? undefined : NULL;
}

napi_value register_cocoa(napi_env env, napi_value exports)
{
    const napi_property_descriptor functions[] = {
        {.utf8name = "launchCocoaApp", .method = launch, .attributes = napi_default},
        {.utf8name = "closeCocoaWindow", .method = close_window, .attributes = napi_default},
        {.utf8name = "discardCocoaApp", .method = discard, .attributes = napi_default},
    };
    if (napi_define_properties(env, exports, sizeof(functions) / sizeof(functions[0]), functions) != napi_ok) {
        napi_throw_error(env, NULL, "Could not register Cocoa bridge");
        return NULL;
    }
    return exports;
}
