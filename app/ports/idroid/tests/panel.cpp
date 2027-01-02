// SPDX-License-Identifier: GPL-3.0-or-later
#include "panel_socket.h"
#include "panel_wake.h"
#include "panel_reader.h"
#include <cassert>
#include <cstdio>
#include <limits>
#include <thread>

using namespace honguo::panel;
using namespace idroid::hostlink;

static_assert(tag("IDTC") == magic_of("IDTC") && tag("IDFB") == magic_of("IDFB"));
static_assert(sizeof(Packet) == record_size(tag("IDPT")) && sizeof(Packet) == record_size(tag("IDKY")));

static void checkWake()
{
    using Event = PanelWake::Event;
    PanelWake wake;
    assert(wake.available());
    assert(wake.wait(-1, 0) == Event::Timeout);
    for (int i = 0; i < 64; ++i) wake.notify();
    assert(wake.wait(-1, 0) == Event::Change);
    assert(wake.wait(-1, 0) == Event::Timeout);

    int fd[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fd));
    assert(write(fd[0], "x", 1) == 1);
    wake.notify();
    assert(wake.wait(fd[1], 0) == Event::Input);
    char value;
    assert(read(fd[1], &value, 1) == 1 && value == 'x');
    assert(wake.wait(fd[1], 0) == Event::Timeout);
    int aux[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, aux));
    assert(write(fd[0], "a", 1) == 1 && write(aux[0], "v", 1) == 1);
    close(aux[0]);
    wake.notify();
    assert(wake.wait(fd[1], 0, aux[1]) == Event::Auxiliary);
    assert(read(aux[1], &value, 1) == 1 && value == 'v');
    assert(wake.wait(fd[1], 0, aux[1]) == Event::Auxiliary);
    assert(read(aux[1], &value, 1) == 0);
    close(aux[1]);
    assert(wake.wait(fd[1], 0) == Event::Input);
    assert(read(fd[1], &value, 1) == 1 && value == 'a');
    for (int socket : {-1, fd[1]}) {
        std::thread worker([&] { assert(wake.wait(socket, 3000) == Event::Change); });
        wake.notify();
        worker.join();
    }
    close(fd[0]);
    assert(wake.wait(fd[1], 0) == Event::Input);
    assert(read(fd[1], &value, 1) == 0);
    close(fd[1]);
    assert(wake.wait(fd[1], 0) == Event::Closed);
}

static void checkReceive()
{
    int fd[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fd));
    Decoder d;
    assert(!d.advance(17) && d.writable().size == 16);
    const uint32_t stream[] = {
        tag("IDFB"), 2, 1, 1, 0xff0000ff, 0xff00ff00,
        tag("IDCP"), 0, 0x10001, 0x80010002,
        tag("IDFB"), 2, 1, 2, 0xff202020, 0xff303030
    };
    auto *p = reinterpret_cast<const uint8_t *>(stream);
    for (size_t i = 0; i < 16; ++i) {
        assert(write(fd[0], p + i, 1) == 1);
        assert(!readPanel(fd[1], d) && !d.frames);
    }
    auto first = d.writable();
    assert(first.size == 8);
    assert(write(fd[0], p + 16, 4) == 4);
    assert(!readPanel(fd[1], d) && !d.frames && d.writable().size == 4);
    assert(write(fd[0], p + 20, 21) == 21);
    assert(!readPanel(fd[1], d) && d.frames == 1 && d.frame.pixels.data() == first.data);
    assert(!readPanel(fd[1], d) && d.writable().size == 15);
    assert(write(fd[0], p + 41, 18) == 18);
    assert(!readPanel(fd[1], d) && d.frames == 1 && d.frame.pixels.data() == first.data);
    assert(!memcmp(first.data, p + 16, 8) && d.writable().size == 5);
    assert(write(fd[0], p + 59, 5) == 5);
    assert(!readPanel(fd[1], d) && d.frames == 2 && !memcmp(d.frame.pixels.data(), p + 56, 8));
    close(fd[0]);
    assert(readPanel(fd[1], d) == -EPIPE);
    close(fd[1]);
}

static void checkReuse()
{
    constexpr uint32_t width = 1280, height = 800, stride = width + 4;
    constexpr size_t bytes = width * height * 4;
    Decoder d;
    std::vector<uint32_t> pixels(width * height + 4, 0);
    pixels[0] = tag("IDFB");
    pixels[1] = width;
    pixels[2] = height;
    for (size_t i = 4; i < pixels.size(); ++i) pixels[i] = 0xff000000 | (i * 0x52565u);
    assert(d.feed(reinterpret_cast<const uint8_t *>(pixels.data()), bytes + 16));
    std::array<std::vector<uint32_t>, 3> queue;
    std::array<Stamp, 3> stamps{};
    std::vector<uint32_t> full(height * stride, 0xcbcbcbcb);
    for (auto &image : queue) image = full;
    const uint32_t shape[] = {tag("IDCB"), 2, 2, 1, 0x00123456, 0xffff0000, 0x80ffff40, 0x01ff8080};
    assert(d.feed(reinterpret_cast<const uint8_t *>(shape), sizeof shape));
    for (unsigned i = 0; i < 30; ++i) {
        const uint32_t packed = static_cast<uint16_t>(i * 47 - 10) | uint32_t(uint16_t(i * 29 - 3)) << 16;
        const uint32_t pos[] = {tag("IDCP"), packed, (32u << 16) + 32, (height << 16) + width +
            (i == 10 ? 0u : 0x80000000u)};
        assert(d.feed(reinterpret_cast<const uint8_t *>(pos), sizeof pos));
        if (i == 12 || i == 15) {
            const uint32_t power[] = {tag("IDPW"), i == 15, 0, 0};
            assert(d.feed(reinterpret_cast<const uint8_t *>(power), sizeof power));
        }
        if (i == 19) {
            pixels[42] = 0xff753187;
            assert(d.feed(reinterpret_cast<const uint8_t *>(pixels.data()), bytes + 16));
        }
        if (i == 24) assert(d.feed(reinterpret_cast<const uint8_t *>(shape), sizeof shape));
        const auto n = i % queue.size();
        auto &stamp = stamps[n];
        const auto changed = d.copy(reinterpret_cast<uint8_t *>(queue[n].data()), stride * 4, stamp, &stamp);
        d.copy(reinterpret_cast<uint8_t *>(full.data()), stride * 4);
        assert(queue[n] == full && full[width] == 0xcbcbcbcb);
        if (i < 3 || (i >= 12 && i <= 17) || (i >= 19 && i <= 21)) assert(changed >= bytes);
        else assert(changed <= 2 * 32 * 32 * 4);
    }
}

static void checkGeometry()
{
    const uint32_t full[] = {tag("IDFB"), 2, 1, 1, 0xff000000, 0xffffffff};
    const uint32_t size[] = {tag("IHG1"), 2560, 1682, 2};
    const uint32_t rows[] = {kRows, 0, 1, 3};
    const uint32_t invalid[] = {kGeometry, 0, 1, 4};
    auto feed = [](Decoder &d, const auto &packet) {
        return d.feed(reinterpret_cast<const uint8_t *>(packet), sizeof packet);
    };
    Decoder legacy;
    assert(!feed(legacy, size));
    Decoder d;
    assert(feed(d, full));
    d.allowGeometry = true;
    assert(feed(d, size) && d.geometry == ((2560u << 16) | 1682u));
    assert(d.frames == 1 && d.frame.pixels.capacity() == 0);
    assert(feed(d, full) && !d.geometry && d.frames == 2);
    assert(feed(d, size) && !feed(d, rows));
    Decoder bad;
    bad.allowGeometry = true;
    assert(!feed(bad, invalid));
}

int main()
{
    checkGeometry();
    checkWake();
    checkReceive();
    checkReuse();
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
    KeyStroke stroke;
    HeldKeys held;
    assert(stroke.build(0x16, 8, held) && stroke.count == 4); // Command-S
    assert(stroke.events[0][2] == 0xe3 && stroke.events[0][3] == 1);
    assert(stroke.events[1][2] == 0x16 && stroke.events[1][3] == 1);
    assert(stroke.events[2][2] == 0x16 && stroke.events[2][3] == 0);
    assert(stroke.events[3][2] == 0xe3 && stroke.events[3][3] == 0);
    assert(stroke.build(0x10, 15, held) && stroke.count == 10);
    for (unsigned i = 0; i < 5; ++i) {
        assert(stroke.events[i][2] == stroke.events[9 - i][2]);
        assert(stroke.events[i][3] && !stroke.events[9 - i][3]);
    }
    held[0xe7] = true; // A physical right Command must not be released.
    assert(stroke.build(0x16, 8, held) && stroke.count == 2);
    held[0x16] = true;
    assert(!stroke.build(0x16, 8, held));
    assert(!stroke.build(0xe0, 0, held) && !stroke.build(0, 0, held));
    assert(!stroke.build(4, 16, held));
    assert(input(p, Pointer, 3, 0, .5f, 1) && p[0] == tag("IDPT") && p[1] == 3 && p[2] == 1);
    assert(p[3] == 0x3f000000 && p[4] == 0x3f800000);
    assert(input(p, Keyboard, 4, 1, 0, 0) && p[1] == 7 && p[2] == 4 && p[3] == 1);
    assert(input(p, Scroll, 0, 0, 0, -1) && p[1] == 0xbf800000);
    assert(input(p, Trackpad, 0, 3, 0, 0) && p[0] == tag("IDTP"));
    assert(!input(p, Touch, 10, 0, 0, 0));
    assert(!input(p, Touch, 1, 4, 0, 0));
    assert(!input(p, Pointer, 0, 0, std::numeric_limits<float>::quiet_NaN(), 0));
    assert(!input(p, Pointer, 0, 0, -1, 0));
    HeldInput sent;
    for (const Packet &event : {
             Packet{tag("IDKY"), 7, 0xe3, 1, 0}, Packet{tag("IDKY"), 7, 4, 1, 0},
             Packet{tag("IDKY"), 7, 4, 0, 0}, Packet{tag("IDKY"), 7, 5, 1, 0},
             Packet{tag("IDTC"), 3, 0, 45, 67}, Packet{tag("IDTC"), 3, 1, 46, 68},
             Packet{tag("IDTP"), 1, 0, 7, 9}, Packet{tag("IDTP"), 1, 2, 7, 9},
             Packet{tag("IDPT"), 3, 1, 8, 9}})
        sent.sent(event);
    std::vector<Packet> cancelled;
    const auto release = [&](const Packet &event) { cancelled.push_back(event); return true; };
    assert(sent.release(release) && sent.release(release) && sent.keys.none());
    assert((cancelled == std::vector<Packet>{
        {tag("IDTC"), 3, 3, 46, 68}, {tag("IDPT"), 0, 1, 8, 9},
        {tag("IDKY"), 7, 5, 0, 0}, {tag("IDKY"), 7, 0xe3, 0, 0}}));
    sent.sent(Packet{tag("IDTP"), 9, 0, 1, 2});
    assert(!sent.release([](const Packet &) { return false; }));
    puts("panel: stream boundaries, cursor clipping, power and HID packets OK");
}
