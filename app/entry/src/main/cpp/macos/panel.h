// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <napi/native_api.h>
#include <cstdint>
#include <optional>
#include <string>

namespace honguo::panel {
struct SurfaceUpdate {
    uint64_t id;
    bool attached;
};
std::optional<SurfaceUpdate> readSurface(napi_env env, napi_callback_info info);
void start(const std::string &home);
void stop();
void status(napi_env env, napi_value target, uint32_t initialWidth, uint32_t initialHeight);
bool isVisible();
void foreground(bool shown);
void setCursorOverlay(bool enable);
napi_value cursor(napi_env env, napi_callback_info info);
napi_value surface(napi_env env, napi_callback_info info);
napi_value event(napi_env env, napi_callback_info info);
napi_value menuHeight(napi_env env, napi_callback_info info);
napi_value clipboard(napi_env env, napi_callback_info info);
napi_value beginUnicode(napi_env env, napi_callback_info info);
napi_value unicodeState(napi_env env, napi_callback_info info);
} // namespace honguo::panel
