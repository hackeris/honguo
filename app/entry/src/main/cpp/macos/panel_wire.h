// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// iDroid kernel/hostlink.h panel protocol. Both sides run on little-endian
// ARM64. The Unix connection is a byte stream, not a packet socket.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace honguo::panel {

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
constexpr uint32_t tag(const char (&name)[5])
{
    return name[0] | (name[1] << 8) | (name[2] << 16) | (uint32_t(name[3]) << 24);
}

using Packet = std::array<uint32_t, 5>;
static_assert(sizeof(Packet) == 20);

inline uint32_t bits(float value)
{
    uint32_t word;
    memcpy(&word, &value, sizeof value);
    return word;
}

enum Input { Touch = 1, Pointer, Keyboard, Scroll, Trackpad };

inline bool input(Packet &out, int kind, uint32_t a, uint32_t b, float x, float y)
{
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    if (kind == Keyboard) {
        if (a < 4 || a > 0xe7 || b > 1) return false;
        out = {tag("IDKY"), 7, a, b, 0};
    } else if (kind == Scroll) {
        if (std::abs(x) > 4096 || std::abs(y) > 4096) return false;
        out = {tag("IDCR"), bits(y), bits(x), 0, 0};
    } else {
        if (x < 0 || x > 1 || y < 0 || y > 1) return false;
        if (kind == Pointer && a <= 31) out = {tag("IDPT"), a, 1, bits(x), bits(y)};
        else if ((kind == Touch || kind == Trackpad) && a < 10 && b < 4)
            out = {kind == Touch ? tag("IDTC") : tag("IDTP"), a, b, bits(x), bits(y)};
        else return false;
    }
    return true;
}

struct Bitmap {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> pixels;
};

class Decoder {
public:
    Bitmap frame;
    bool dirty = false;
    bool power = true;
    uint32_t frames = 0;

    bool feed(const uint8_t *p, size_t size)
    {
        while (size) {
            if (headerBytes < sizeof header) {
                const size_t n = std::min(size, sizeof header - headerBytes);
                memcpy(reinterpret_cast<uint8_t *>(header.data()) + headerBytes, p, n);
                headerBytes += n;
                p += n;
                size -= n;
                if (headerBytes < sizeof header) continue;
                if (!begin()) return false;
                if (!remaining) {
                    headerBytes = 0;
                    continue;
                }
            }
            const size_t n = std::min(size, remaining);
            memcpy(incoming.data() + incoming.size() - remaining, p, n);
            remaining -= n;
            p += n;
            size -= n;
            if (!remaining) finish();
        }
        return true;
    }

    // Check the guest image before adding the separate cursor. A black
    // initial frame or an alpha-only change is not a visible desktop.
    bool hasColorVariation() const
    {
        if (!power || !frames || frame.pixels.size() < 8) return false;
        const auto *p = frame.pixels.data();
        for (size_t i = 4; i + 4 <= frame.pixels.size(); i += 4)
            if (p[i] != p[0] || p[i + 1] != p[1] || p[i + 2] != p[2]) return true;
        return false;
    }

    // Render an immutable frame and its separate cursor into the window's
    // padded RGBA rows. A cursor move can be presented without a new frame.
    void copy(uint8_t *dst, size_t stride) const
    {
        const size_t row = size_t(frame.width) * 4;
        for (uint32_t y = 0; y < frame.height; ++y) {
            if (power) memcpy(dst + y * stride, frame.pixels.data() + row * y, row);
            else {
                auto *pixels = reinterpret_cast<uint32_t *>(dst + y * stride);
                std::fill_n(pixels, frame.width, 0xff000000u);
            }
        }
        if (!power || !visible || !cw || !ch || !pw || !ph || cursor.pixels.empty()) return;
        const auto scale = [](int p, uint32_t actual, uint32_t panel) {
            return int(int64_t(p) * actual / panel);
        };
        const int left = scale(cx, frame.width, pw), top = scale(cy, frame.height, ph);
        const int w = std::max(1, scale(cw, frame.width, pw));
        const int h = std::max(1, scale(ch, frame.height, ph));
        for (int y = std::max(top, 0); y < std::min(top + h, int(frame.height)); ++y) {
            const auto sy = uint64_t(y - top) * cursor.height / h;
            for (int x = std::max(left, 0); x < std::min(left + w, int(frame.width)); ++x) {
                const auto sx = uint64_t(x - left) * cursor.width / w;
                const auto *s = cursor.pixels.data() + 4 * (sy * cursor.width + sx);
                auto *d = dst + y * stride + 4 * x;
                for (int i = 0; i < 3; ++i) d[i] = (int(s[i]) * s[3] + int(d[i]) * (255 - s[3]) + 127) / 255;
                d[3] = 255;
            }
        }
    }

private:
    std::array<uint32_t, 4> header{};
    size_t headerBytes = 0, remaining = 0;
    std::vector<uint8_t> incoming;
    Bitmap cursor;
    bool visible = false;
    int cx = 0, cy = 0;
    uint32_t cw = 0, ch = 0, pw = 0, ph = 0;

    bool begin()
    {
        const auto [type, a, b, c] = header;
        if (type == tag("IDFB") || type == tag("IDCB")) {
            const uint32_t limit = type == tag("IDFB") ? 4096 : 1024;
            if (!a || !b || a > limit || b > limit || a * b > 8294400) return false;
            remaining = a * b * 4;
            incoming.resize(remaining);
        } else if (type == tag("IDPW")) {
            power = a != 0;
            dirty = true;
        } else if (type == tag("IDCP")) {
            cx = int16_t(a);
            cy = int16_t(a >> 16);
            cw = b & 0xffff;
            ch = b >> 16;
            visible = c >> 31;
            pw = c & 0xffff;
            ph = (c >> 16) & 0x7fff;
            dirty = true;
        } else {
            // Opted-in colour transforms have payloads. We never request them.
            if (type == tag("IDCX") || (type & 0xff) != 'I') return false;
            for (int shift = 8; shift < 32; shift += 8) {
                const uint8_t ch = type >> shift;
                if (!(ch >= 'A' && ch <= 'Z') && !(ch >= '0' && ch <= '9')) return false;
            }
        }
        return true;
    }

    void finish()
    {
        const bool picture = header[0] == tag("IDFB");
        Bitmap &bitmap = picture ? frame : cursor;
        bitmap.width = header[1];
        bitmap.height = header[2];
        bitmap.pixels.swap(incoming);
        if (picture) ++frames;
        headerBytes = 0;
        dirty = true;
    }
};

} // namespace honguo::panel
