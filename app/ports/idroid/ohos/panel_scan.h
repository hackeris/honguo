// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "hostlink.h"
#include "panel_rows.h"
#include <cstddef>
#include <cstring>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace honguo::panel {

// One per connected reader. The last wire image doubles as the conversion
// target. The reader finishes writing each packet before the next call.
// A short write ends the connection, so a reconnect always starts with IDFB.
class Scanout {
public:
    struct Block {
        uint32_t header[4];
        const uint8_t *data;
        size_t size;
    };

    // The client has switched away from its last software frame.
    void invalidate() { needsFullFrame = true; }

    Block read(const idroid::hostlink::Picture &p, uint32_t sequence, bool rows)
    {
        const size_t source = p.rgba16f ? 8 : 4;
        if (!validFrame(p.width, p.height) || !p.pixels || (p.rgba16f && p.bgr10xr) ||
            p.bytes_per_row < p.width * source || p.bytes_per_row > SIZE_MAX / p.height) return {};
        const bool resized = width != p.width || height != p.height;
        const size_t pitch = p.width * 4;
        if (resized) {
            width = p.width;
            height = p.height;
            pixels.resize(pitch * height);
        }
        uint32_t first = height, end = 0;
        for (uint32_t y = 0; y < height; ++y) {
            const auto *s = p.pixels + y * p.bytes_per_row;
            auto *d = pixels.data() + y * pitch;
            if (convert(s, d, p) || resized) {
                if (!end) first = y;
                end = y + 1;
            }
        }
        if (needsFullFrame) {
            needsFullFrame = false;
            return {{kFullFrame, width, height, sequence}, pixels.data(), pixels.size()};
        }
        if (!end) return {};
        // A partial frame is also copied once into the receiver's current
        // image. Prefer a full frame and a buffer swap for broad changes.
        const uint32_t count = end - first;
        if (rows && count <= height / 2)
            return {{kRows, first, count, sequence}, pixels.data() + pitch * first, pitch * count};
        return {{kFullFrame, width, height, sequence}, pixels.data(), pixels.size()};
    }

private:
    uint32_t width = 0, height = 0;
    bool needsFullFrame = false;
    std::vector<uint8_t> pixels;

    static uint32_t xr(uint32_t v)
    {
        v &= 1023;
        return v <= 384 ? 0 : v >= 894 ? 255 : (v - 384 + 1) >> 1;
    }

#if defined(__aarch64__)
    static uint32x4_t xr(uint32x4_t v)
    {
        const auto limited = vandq_u32(v, vdupq_n_u32(1023));
        const auto relative = vqsubq_u32(limited, vdupq_n_u32(384));
        return vminq_u32(vrshrq_n_u32(relative, 1), vdupq_n_u32(255));
    }

    template<bool extended>
    static uint8x16_t opaque(const uint8_t *s)
    {
        const auto src = vld1q_u8(s);
        const auto alpha = vdupq_n_u32(0xff000000);
        if constexpr (extended) {
            const auto px = vreinterpretq_u32_u8(src);
            const auto rg = vorrq_u32(xr(vshrq_n_u32(px, 20)), vshlq_n_u32(xr(vshrq_n_u32(px, 10)), 8));
            return vreinterpretq_u8_u32(vorrq_u32(alpha, vorrq_u32(rg, vshlq_n_u32(xr(px), 16))));
        }
        const uint8x16_t swizzle = {2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15};
        return vorrq_u8(vqtbl1q_u8(src, swizzle), vreinterpretq_u8_u32(alpha));
    }

    template<bool extended>
    static bool blocks(const uint8_t *s, uint8_t *d, uint32_t width)
    {
        bool changed = false;
        for (uint32_t x = 0; x + 16 <= width; x += 16, d += 64, s += 64) {
            const auto a = opaque<extended>(s);
            const auto b = opaque<extended>(s + 16);
            const auto c = opaque<extended>(s + 32);
            const auto e = opaque<extended>(s + 48);
            // Any differing channel counts. Skip writes to unchanged blocks.
            const auto ab = vorrq_u8(veorq_u8(a, vld1q_u8(d)), veorq_u8(b, vld1q_u8(d + 16)));
            const auto ce = vorrq_u8(veorq_u8(c, vld1q_u8(d + 32)), veorq_u8(e, vld1q_u8(d + 48)));
            if (!vmaxvq_u8(vorrq_u8(ab, ce))) continue;
            vst1q_u8(d, a);
            vst1q_u8(d + 16, b);
            vst1q_u8(d + 32, c);
            vst1q_u8(d + 48, e);
            changed = true;
        }
        return changed;
    }
#endif

    static bool convert(const uint8_t *s, uint8_t *d, const idroid::hostlink::Picture &p)
    {
        bool changed = false;
        uint32_t x = 0;
#if defined(__aarch64__)
        if (!p.rgba16f) {
            changed = p.bgr10xr ? blocks<true>(s, d, p.width) : blocks<false>(s, d, p.width);
            x = p.width & ~15u;
            s += x * 4;
            d += x * 4;
        }
#endif
        for (; x < p.width; ++x, d += 4, s += p.rgba16f ? 8 : 4) {
            uint32_t pixel = 0xff000000u;
            if (p.rgba16f) {
                _Float16 half[4];
                memcpy(half, s, sizeof half);
                for (int channel = 0; channel < 3; ++channel) {
                    const float v = half[channel];
                    const uint32_t c = v > 0 ? (v >= 1 ? 255 : uint32_t(v * 255 + 0.5f)) : 0;
                    pixel |= c << (channel * 8);
                }
            } else if (p.bgr10xr) {
                uint32_t packed;
                memcpy(&packed, s, sizeof packed);
                pixel |= xr(packed >> 20) | (xr(packed >> 10) << 8) | (xr(packed) << 16);
            } else {
                pixel |= s[2] | (uint32_t(s[1]) << 8) | (uint32_t(s[0]) << 16);
            }
            uint32_t old;
            memcpy(&old, d, sizeof old);
            if (old == pixel) continue;
            memcpy(d, &pixel, sizeof pixel);
            changed = true;
        }
        return changed;
    }
};

} // namespace honguo::panel
