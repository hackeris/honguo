// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/panel_scan.h"
#include "panel_wire.h"

#include <cassert>
#include <cstdio>

using namespace honguo::panel;
using idroid::hostlink::Picture;

static_assert(kRows == tag("HGR1"));

static void receive(Decoder &decoder, const Scanout::Block &block)
{
    // Neither a split header nor an incomplete row is visible.
    const auto before = decoder.frame.pixels;
    const auto *p = reinterpret_cast<const uint8_t *>(block.header);
    assert(block.size && decoder.feed(p, 7) && decoder.feed(p + 7, 9));
    assert(decoder.feed(block.data, block.size - 1));
    assert(decoder.frame.pixels == before);
    assert(decoder.feed(block.data + block.size - 1, 1));
}

static void checkFrames()
{
    // Same area after a size change, alpha-only changes and the first
    // frame on a reconnect must all behave independently of content.
    std::array<uint8_t, 32 * 2 * 4> pixels{};
    Picture p{pixels.data(), 32, 2, 128, false};
    Scanout scan;
    Decoder decoder;
    receive(decoder, scan.read(p, 1, true));
    assert(decoder.frame.pixels[0] == 0 && decoder.frame.pixels[3] == 255);
    pixels.fill(255);
    receive(decoder, scan.read(p, 2, true));
    assert(!memcmp(decoder.frame.pixels.data(), pixels.data(), pixels.size()));
    assert(!scan.read(p, 3, true).size);
    pixels[3] = 41;
    assert(!scan.read(p, 4, true).size);
    scan.invalidate();
    Decoder afterHost;
    const auto unchanged = scan.read(p, 4, true);
    assert(unchanged.header[0] == kFullFrame && unchanged.size == pixels.size());
    receive(afterHost, unchanged);
    assert(afterHost.frame.pixels == decoder.frame.pixels);
    assert(!scan.read(p, 4, true).size);
    pixels[129] = 0;
    auto full = scan.read(p, 5, false);
    assert(full.header[0] == tag("IDFB") && full.size == pixels.size());
    receive(decoder, full);
    p.width = 16;
    p.height = 4;
    p.bytes_per_row = 64;
    auto resized = scan.read(p, 6, true);
    assert(resized.header[0] == tag("IDFB") && resized.header[1] == 16 && resized.header[2] == 4);
    receive(decoder, resized);
    assert(Scanout().read(p, 7, true).header[0] == tag("IDFB"));
    p.bytes_per_row = 63;
    assert(!scan.read(p, 8, true).size);
    p.bytes_per_row = UINT64_MAX;
    assert(!scan.read(p, 9, true).size);
    const uint32_t invalid[][4] = {{kRows, 4, 1, 1}, {kRows, 3, 2, 1}, {kRows, 0, 0, 1},
                                  {kRows, 0, UINT32_MAX, 1}, {kRows, UINT32_MAX, 1, 1}};
    for (auto &header : invalid) {
        auto trial = decoder;
        assert(!trial.feed(reinterpret_cast<const uint8_t *>(header), sizeof header));
    }
    const uint32_t row[4] = {kRows, 0, 1, 1};
    Decoder empty;
    assert(!empty.feed(reinterpret_cast<const uint8_t *>(row), sizeof row));
}

static void checkColors()
{
    // Compare every XR10 input code, including a non-vector tail.
    std::vector<uint32_t> xr(1027);
    for (uint32_t i = 0; i < xr.size(); ++i)
        xr[i] = i % 1024 | ((i + 353) % 1024 << 10) | ((i + 672) % 1024 << 20) | 0xc0000000;
    Picture p{reinterpret_cast<const uint8_t *>(xr.data()), uint32_t(xr.size()), 1, xr.size() * 4, false, true};
    Scanout scan;
    auto frame = scan.read(p, 1, true);
    assert(frame.size == xr.size() * 4);
    for (uint32_t i = 0; i < xr.size(); ++i) {
        for (int c = 0; c < 3; ++c) {
            const int v = (xr[i] >> (20 - 10 * c)) & 1023;
            const int expected = std::clamp(((v - 384) * 255 + 255) / 510, 0, 255);
            assert(frame.data[i * 4 + c] == expected);
        }
        assert(frame.data[i * 4 + 3] == 255);
    }
    xr[0] |= 3; // still below the input black level
    assert(!scan.read(p, 2, true).size);
    // FP16 encodings for [-1, .5, 1.5, 0] and [1, 0, .25, 1].
    const uint16_t half[] = {0xbc00, 0x3800, 0x3e00, 0, 0x3c00, 0, 0x3400, 0x3c00};
    const uint8_t expected[] = {0, 128, 255, 255, 255, 0, 64, 255};
    p = {reinterpret_cast<const uint8_t *>(half), 2, 1, sizeof half, true};
    frame = scan.read(p, 3, true);
    assert(frame.size == sizeof expected && !memcmp(frame.data, expected, sizeof expected));
    assert(!scan.read(p, 4, true).size);
}

static void checkRows(uint32_t w, uint32_t h, int changes)
{
    const size_t stride = w * 4 + 13;
    std::vector<uint8_t> src(stride * h);
    Picture p{src.data(), w, h, stride, false};
    Scanout scan;
    Decoder decoder;
    receive(decoder, scan.read(p, 1, true));
    std::array<std::vector<uint8_t>, 3> buffers;
    std::array<Stamp, 3> stamps{};
    std::vector<uint8_t> baseline((w + 4) * h * 4, 0xcd);
    for (auto &buf : buffers) buf = baseline;
    const uint32_t shape[] = {tag("IDCB"), 1, 1, 1, 0x8023a17f};
    assert(decoder.feed(reinterpret_cast<const uint8_t *>(shape), sizeof shape));
    for (uint32_t i = 0; i < uint32_t(changes); ++i) {
        const uint32_t x = (i * 7 + 13) % w, y = (i * 11 + 3) % h;
        src[stride * y + 4 * w]++; // row padding
        assert(!scan.read(p, i, true).size);
        src[stride * y + 4 * x + i % 3] ^= uint8_t(i % 255 + 1);
        auto update = scan.read(p, i + 2, true);
        assert(update.header[0] == kRows && update.header[1] == y && update.header[2] == 1);
        assert(update.size == w * 4 && update.header[3] == i + 2);
        receive(decoder, update);
        const uint32_t cursor[] = {tag("IDCP"), x | (y << 16), 5 | (3 << 16), w | (h << 16) | 0x80000000};
        assert(decoder.feed(reinterpret_cast<const uint8_t *>(cursor), sizeof cursor));
        if (i == 15 || i == 20) {
            const uint32_t power[] = {tag("IDPW"), i == 20, 0, 0};
            assert(decoder.feed(reinterpret_cast<const uint8_t *>(power), sizeof power));
        }
        const size_t pitch = (w + 4) * 4;
        const auto j = i % buffers.size();
        size_t copied = decoder.copy(buffers[j].data(), pitch, stamps[j], &stamps[j]);
        decoder.copy(baseline.data(), pitch);
        assert(buffers[j] == baseline);
        if (i >= 3 && (i < 15 || i > 22)) assert(copied <= 3 * w * 4 + 2 * 5 * 3 * 4);
        for (uint32_t col = 0; col < w; ++col) {
            const auto *s = src.data() + stride * y + col * 4;
            const auto *d = decoder.frame.pixels.data() + (size_t(y) * w + col) * 4;
            assert(d[0] == s[2] && d[1] == s[1] && d[2] == s[0] && d[3] == 255);
        }
    }
    src[0] ^= 1;
    src[(h - 1) * stride] ^= 2;
    const auto widespread = scan.read(p, 997, true);
    assert(widespread.header[0] == tag("IDFB") && widespread.size == w * h * 4);
    receive(decoder, widespread);
}

int main()
{
    checkFrames();
    checkColors();
    for (auto w : {1, 7, 15, 16, 17, 31, 32, 33, 61}) checkRows(w, 37, 107);
    checkRows(1280, 840, 7);
    puts("panel scan: solid, XR10, FP16, changed rows, partial records, rotation and native buffer reuse OK");
}
