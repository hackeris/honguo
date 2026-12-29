// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel_wire.h"
#include "panel_reader.h"
#include <cassert>
#include <cstdio>
#include <limits>

using namespace honguo::panel;
using namespace idroid::hostlink;

static_assert(tag("IDTC") == magic_of("IDTC") && tag("IDFB") == magic_of("IDFB"));
static_assert(sizeof(Packet) == record_size(tag("IDPT")) && sizeof(Packet) == record_size(tag("IDKY")));

int main()
{
    const uint32_t inputStream[] = {
        tag("IDPW"), 1, 60, 0,
        tag("IXY0"), 0, 0, 0,
        tag("IDFB"), 2, 1, 7, 0xff0000ff, 0xff00ff00,
        tag("IDCB"), 2, 1, 1, 0xffcccccc, 0xffff0000,
        tag("IDCP"), 0x0000ffff, 0x10002, 0x80010002
    };
    for (size_t part = 1; part <= sizeof inputStream; ++part) {
        Decoder d;
        assert(!d.hasColorVariation());
        const auto *bytes = reinterpret_cast<const uint8_t *>(inputStream);
        for (size_t offset = 0; offset < sizeof inputStream; offset += part)
            assert(d.feed(bytes + offset, std::min(part, sizeof inputStream - offset)));
        assert(d.dirty && d.frames == 1 && d.frame.width == 2 && d.frame.height == 1);
        assert(d.hasColorVariation());
        uint32_t out[4] = {0, 0, 0x12345678, 0xaabbccdd};
        d.copy(reinterpret_cast<uint8_t *>(out), 16);
        assert(out[0] == 0xffff0000 && out[1] == 0xff00ff00);
        assert(out[2] == 0x12345678 && out[3] == 0xaabbccdd);
        const uint32_t off[] = {tag("IDPW"), 0, 0, 0};
        assert(d.feed(reinterpret_cast<const uint8_t *>(off), sizeof off));
        assert(!d.hasColorVariation());
        d.copy(reinterpret_cast<uint8_t *>(out), 16);
        assert(out[0] == 0xff000000 && out[1] == out[0]);
    }
    Decoder blank;
    const uint32_t solid[] = {
        tag("IDFB"), 2, 1, 1, 0xff202020, 0x80202020,
        tag("IDCB"), 2, 1, 1, 0xffcccccc, 0xffff0000,
        tag("IDCP"), 0x0000ffff, 0x10002, 0x80010002
    };
    assert(blank.feed(reinterpret_cast<const uint8_t *>(solid), sizeof solid));
    assert(blank.frames == 1 && !blank.hasColorVariation());
    const uint32_t bad[][4] = {
        {0,0,0,0}, {tag("IDFB"),0,20,1}, {tag("IDCB"),1025,20,1},
        {tag("IDFB"),65536,65536,1}, {tag("IDFB"),4096,4096,1}, {tag("IDCX"),0,0,0}
    };
    for (auto &packet : bad) {
        Decoder d;
        assert(!d.feed(reinterpret_cast<const uint8_t *>(packet), sizeof packet));
    }
    Packet p;
    assert(input(p, Pointer, 3, 0, .5f, 1) && p[0] == tag("IDPT") && p[1] == 3 && p[2] == 1);
    assert(p[3] == 0x3f000000 && p[4] == 0x3f800000);
    assert(input(p, Keyboard, 4, 1, 0, 0) && p[1] == 7 && p[2] == 4 && p[3] == 1);
    assert(input(p, Scroll, 0, 0, 0, -1) && p[1] == 0xbf800000);
    assert(input(p, Trackpad, 0, 3, 0, 0) && p[0] == tag("IDTP"));
    assert(!input(p, Touch, 10, 0, 0, 0));
    assert(!input(p, Touch, 1, 4, 0, 0));
    assert(!input(p, Pointer, 0, 0, std::numeric_limits<float>::quiet_NaN(), 0));
    assert(!input(p, Pointer, 0, 0, -1, 0));
    puts("panel: stream boundaries, cursor clipping, power and HID packets OK");
}
