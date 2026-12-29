// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the same socket handshake and frame decoder as the HarmonyOS app.
#include "panel_socket.h"
#include <cstdio>
#include <poll.h>

using namespace honguo::panel;

int main()
{
    setbuf(stdout, nullptr);
    int fd;
    while ((fd = connectPanel("/mac/panel.sock")) < 0) {
        if (fd != -ENOENT && fd != -ECONNREFUSED && fd != -EAGAIN) {
            printf("HONGUO_PANEL connect error=%d\n", fd);
            return 1;
        }
        usleep(100000);
    }
    puts("HONGUO_PANEL connected");
    Decoder decoder;
    std::vector<uint8_t> buffer(256 * 1024);
    for (;;) {
        pollfd pfd{fd, POLLIN, 0};
        int rc = poll(&pfd, 1, -1);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0 || !(pfd.revents & POLLIN)) return 2;
        auto count = recv(fd, buffer.data(), buffer.size(), 0);
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (count <= 0) return 3;
        auto previous = decoder.frames;
        if (!decoder.feed(buffer.data(), static_cast<size_t>(count))) return 4;
        if (previous == decoder.frames || !decoder.power) continue;
        auto &f = decoder.frame;
        // Ignore alpha, cursor overlays, and initial uniform clears.
        bool varied = false;
        for (size_t i = 4; i < f.pixels.size(); i += 4) {
            if (memcmp(f.pixels.data(), f.pixels.data() + i, 3)) {
                varied = true;
                break;
            }
        }
        if (varied || decoder.frames == 1 || decoder.frames % 60 == 0)
            printf("HONGUO_PANEL frame=%u size=%ux%u varied=%d\n", decoder.frames, f.width, f.height, varied);
        if (varied) return 0;
    }
}
