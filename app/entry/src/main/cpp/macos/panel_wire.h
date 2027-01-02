// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// iDroid kernel/hostlink.h panel protocol. Both sides run on little-endian
// ARM64. The Unix connection is a byte stream, not a packet socket.
#include "ohos/panel_rows.h"
#include <algorithm>
#include <array>
#include <bitset>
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

enum Input { Touch = 1, Pointer, Keyboard, Scroll, Trackpad, Stroke, Unicode, Release };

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

using HeldKeys = std::bitset<0xe8>;

// A blur can discard the queued half of a physical gesture while Unicode
// input is still draining. Release only events actually sent on this socket.
struct HeldInput {
    HeldKeys keys;
    Packet pointer{};
    std::array<Packet, 10> contacts{};

    // Only validated single input records reach this point. Atomic virtual
    // chords restore the original set of keys without changing it.
    void sent(const Packet &p)
    {
        switch (p[0]) {
        case tag("IDKY"): keys[p[2]] = p[3] != 0; break;
        case tag("IDPT"): pointer = p; break;
        case tag("IDTC"):
        case tag("IDTP"): contacts[p[1]] = p; break;
        }
    }

    template<class Send>
    bool release(Send send)
    {
        for (auto &p : contacts) {
            if (!p[0] || p[2] >= 2) continue;
            p[2] = 3; // cancel at the last delivered position
            if (!send(p)) return false;
        }
        if (pointer[1]) {
            pointer[1] = 0;
            if (!send(pointer)) return false;
        }
        for (unsigned key = 4; key < keys.size(); ++key) {
            if (keys[key] && !send(Packet{tag("IDKY"), 7, key, 0, 0})) return false;
        }
        keys.reset();
        return true;
    }
};

// One write for a virtual keystroke and its optional HID modifiers.
// A physical modifier already held by the user must survive the chord.
struct KeyStroke {
    std::array<Packet, 10> events;
    size_t count = 0;

    // MacKeyMap.textKeys uses one Unicode Hex Input chord per printable
    // BMP character. Never leave an Option key or a hex digit held.
    bool unicode(uint32_t code, const HeldKeys &held)
    {
        count = 0;
        if (held.any()) return false;
        if (code == '\n' || code == '\r' || code == '\t')
            return build(code == '\t' ? 0x2b : 0x28, 0, held);
        if (code < 32 || (code >= 0x7f && code < 0xa0) ||
            (code >= 0xd800 && code <= 0xdfff) || code > 0xffff) return false;
        input(events[count++], Keyboard, 0xe2, 1, 0, 0);
        for (int bits = 12; bits >= 0; bits -= 4) {
            const unsigned n = (code >> bits) & 15;
            const unsigned key = n >= 10 ? 4 + n - 10 : n ? 0x1d + n : 0x27;
            input(events[count++], Keyboard, key, 1, 0, 0);
            input(events[count++], Keyboard, key, 0, 0, 0);
        }
        input(events[count++], Keyboard, 0xe2, 0, 0, 0);
        return true;
    }

    bool build(uint32_t key, uint32_t modifiers, const HeldKeys &held)
    {
        count = 0;
        if (key < 4 || key >= 0xe0 || modifiers > 15 || held[key]) return false;
        for (unsigned i = 0; i < 4; ++i)
            if ((modifiers & (1u << i)) && !held[0xe0 + i] && !held[0xe4 + i])
                input(events[count++], Keyboard, 0xe0 + i, 1, 0, 0);
        size_t release = count;
        input(events[count++], Keyboard, key, 1, 0, 0);
        input(events[count++], Keyboard, key, 0, 0, 0);
        while (release) {
            const auto usage = events[--release][2];
            input(events[count++], Keyboard, usage, 0, 0, 0);
        }
        return true;
    }
};

struct Bitmap {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> pixels;
};

// A buffer belongs to one native window. Track what we actually wrote
// into each buffer, independent of the order the queue returns them.
struct Stamp {
    uint64_t revision = 0;
    uint32_t left = 0, top = 0, right = 0, bottom = 0;
};

class Decoder {
public:
    Bitmap frame;
    bool dirty = false;
    bool power = true;
    uint32_t frames = 0;

    // Expose exactly one incomplete record (header or payload). The
    // last complete frame remains readable throughout a fragmented recv.
    struct Span { uint8_t *data; size_t size; };
    Span writable()
    {
        if (!remaining)
            return {reinterpret_cast<uint8_t *>(header.data()) + headerBytes, sizeof header - headerBytes};
        auto &data = payload();
        return {data.data() + data.size() - remaining, remaining};
    }

    bool advance(size_t count)
    {
        if (remaining) {
            if (count > remaining) return false;
            remaining -= count;
            if (!remaining) finish();
        } else {
            if (count > sizeof header - headerBytes) return false;
            headerBytes += count;
            if (headerBytes == sizeof header) {
                if (!begin()) return false;
                if (!remaining) headerBytes = 0;
            }
        }
        return true;
    }

    bool feed(const uint8_t *p, size_t size)
    {
        while (size) {
            const auto dst = writable();
            const size_t n = std::min(size, dst.size);
            if (!n) return false;
            memcpy(dst.data, p, n);
            if (!advance(n)) return false;
            p += n;
            size -= n;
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

    // A native buffer can skip several changes. Restore modified rows and
    // the old cursor from the last complete image. The window is write-only.
    size_t copy(uint8_t *dst, size_t stride, Stamp previous = {}, Stamp *written = nullptr) const
    {
        const size_t row = size_t(frame.width) * 4;
        size_t bytes = 0;
        if (!previous.revision || previous.revision < fullRevision || previous.revision > revision) {
            if (power && row == stride) {
                memcpy(dst, frame.pixels.data(), row * frame.height);
            } else {
                for (uint32_t y = 0; y < frame.height; ++y) {
                    if (power) memcpy(dst + y * stride, frame.pixels.data() + row * y, row);
                    else std::fill_n(reinterpret_cast<uint32_t *>(dst + y * stride), frame.width, 0xff000000u);
                }
            }
            bytes = row * frame.height;
        } else if (power) {
            if (previous.revision != revision) {
                for (uint32_t y = 0; y < frame.height; ++y) {
                    if (changedAt[y] <= previous.revision) continue;
                    memcpy(dst + y * stride, frame.pixels.data() + y * row, row);
                    bytes += row;
                }
            }
            if (previous.left < previous.right && previous.right <= frame.width &&
                previous.top < previous.bottom && previous.bottom <= frame.height) {
                const size_t offset = previous.left * 4;
                const size_t span = (previous.right - previous.left) * 4;
                for (uint32_t y = previous.top; y < previous.bottom; ++y) {
                    if (changedAt[y] > previous.revision) continue;
                    memcpy(dst + y * stride + offset, frame.pixels.data() + y * row + offset, span);
                    bytes += span;
                }
            }
        }
        if (written) *written = Stamp{revision};
        if (!power || !visible || !cw || !ch || !pw || !ph || cursor.pixels.empty()) return bytes;
        const auto scale = [](int p, uint32_t actual, uint32_t panel) {
            return int(int64_t(p) * actual / panel);
        };
        const int left = scale(cx, frame.width, pw), top = scale(cy, frame.height, ph);
        const int w = std::max(1, scale(cw, frame.width, pw));
        const int h = std::max(1, scale(ch, frame.height, ph));
        const int x0 = std::max(left, 0), y0 = std::max(top, 0);
        const int x1 = std::min(left + w, int(frame.width)), y1 = std::min(top + h, int(frame.height));
        if (x0 >= x1 || y0 >= y1) return bytes;
        if (written) *written = Stamp{revision, uint32_t(x0), uint32_t(y0), uint32_t(x1), uint32_t(y1)};
        for (int y = y0; y < y1; ++y) {
            const auto sy = uint64_t(y - top) * cursor.height / h;
            for (int x = x0; x < x1; ++x) {
                const auto sx = uint64_t(x - left) * cursor.width / w;
                const auto *s = cursor.pixels.data() + 4 * (sy * cursor.width + sx);
                const auto *base = frame.pixels.data() + y * row + 4 * x;
                auto *d = dst + y * stride + 4 * x;
                for (int i = 0; i < 3; ++i) d[i] = (int(s[i]) * s[3] + int(base[i]) * (255 - s[3]) + 127) / 255;
                d[3] = 255;
            }
        }
        return bytes + size_t(x1 - x0) * (y1 - y0) * 4;
    }

    bool cursorVisible() const { return power && visible && cw && ch && pw && ph && !cursor.pixels.empty(); }
    int cursorX() const { return cx; }
    int cursorY() const { return cy; }
    uint32_t cursorW() const { return cw; }
    uint32_t cursorH() const { return ch; }
    uint32_t cursorPanelW() const { return pw; }
    uint32_t cursorPanelH() const { return ph; }
    const Bitmap &cursorBitmap() const { return cursor; }
    uint64_t cursorImageRevision() const { return cursorImgRev; }
    uint64_t cursorPosRevision() const { return cursorPosRev; }

private:
    std::array<uint32_t, 4> header{};
    size_t headerBytes = 0, remaining = 0;
    uint64_t revision = 0, fullRevision = 0;
    uint64_t cursorImgRev = 0, cursorPosRev = 0;
    std::vector<uint64_t> changedAt;
    std::vector<uint8_t> incoming, incomingCursor;
    Bitmap cursor;
    bool visible = false;
    int cx = 0, cy = 0;
    uint32_t cw = 0, ch = 0, pw = 0, ph = 0;

    std::vector<uint8_t> &payload() { return header[0] == tag("IDCB") ? incomingCursor : incoming; }

    bool begin()
    {
        const auto [type, a, b, c] = header;
        if (type == tag("IDFB") || type == tag("IDCB")) {
            if (!validFrame(a, b) || (type == tag("IDCB") && (a > 1024 || b > 1024))) return false;
            remaining = a * b * 4;
            payload().resize(remaining);
        } else if (type == kRows) {
            if (!b || a >= frame.height || b > frame.height - a) return false;
            remaining = frame.width * 4 * b;
            incoming.resize(remaining);
        } else if (type == tag("IDPW")) {
            if (power != (a != 0)) {
                power = a != 0;
                fullRevision = ++revision;
                dirty = true;
            }
        } else if (type == tag("IDCP")) {
            cx = int16_t(a);
            cy = int16_t(a >> 16);
            cw = b & 0xffff;
            ch = b >> 16;
            visible = c >> 31;
            pw = c & 0xffff;
            ph = (c >> 16) & 0x7fff;
            ++cursorPosRev;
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
        if (header[0] == kRows) {
            const uint32_t first = header[1], count = header[2];
            memcpy(frame.pixels.data() + size_t(first) * frame.width * 4, incoming.data(), incoming.size());
            std::fill_n(changedAt.begin() + first, count, ++revision);
            ++frames;
        } else {
            const bool picture = header[0] == tag("IDFB");
            Bitmap &bitmap = picture ? frame : cursor;
            bitmap.width = header[1];
            bitmap.height = header[2];
            bitmap.pixels.swap(payload());
            if (picture) {
                fullRevision = ++revision;
                changedAt.resize(frame.height);
                ++frames;
            } else {
                ++cursorImgRev;
            }
        }
        headerBytes = 0;
        dirty = true;
    }
};

} // namespace honguo::panel
