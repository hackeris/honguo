// SPDX-License-Identifier: GPL-3.0-or-later
#include "napi_darling.h"
#include "napi_host_probe.h"

static napi_value init(napi_env env, napi_value exports)
{
    if (register_host_probe(env, exports) == NULL) return NULL;
    return register_darling_boot(env, exports);
}

static napi_module module = {
    .nm_version = 1,
    .nm_register_func = init,
    .nm_modname = "honguo_debug",
};

__attribute__((constructor)) static void register_debug(void)
{
    napi_module_register(&module);
}
