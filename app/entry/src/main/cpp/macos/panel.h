// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <napi/native_api.h>
#include <string>

namespace honguo::panel {
void start(const std::string &home);
void stop();
void status(napi_env env, napi_value target);
napi_value foreground(napi_env env, napi_callback_info info);
napi_value surface(napi_env env, napi_callback_info info);
napi_value event(napi_env env, napi_callback_info info);
napi_value menuHeight(napi_env env, napi_callback_info info);
napi_value clipboard(napi_env env, napi_callback_info info);
napi_value beginUnicode(napi_env env, napi_callback_info info);
napi_value unicodeState(napi_env env, napi_callback_info info);
} // namespace honguo::panel
