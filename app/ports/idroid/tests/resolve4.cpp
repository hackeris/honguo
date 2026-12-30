// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/resolve4.h"
#include <arpa/inet.h>
#include <array>
#include <cassert>
#include <cstdio>

int main()
{
    using namespace honguo::net;
    sockaddr_in a{}, b{};
    sockaddr_in6 six{};
    a.sin_family = b.sin_family = AF_INET;
    six.sin6_family = AF_INET6;
    assert(inet_pton(AF_INET, "192.0.2.17", &a.sin_addr) == 1);
    assert(inet_pton(AF_INET, "198.51.100.8", &b.sin_addr) == 1);
    std::array<addrinfo, 6> items{};
    for (size_t i = 0; i < items.size(); ++i) {
        auto& it = items[i];
        it.ai_family = AF_INET;
        it.ai_addr = reinterpret_cast<sockaddr*>(&a);
        it.ai_addrlen = sizeof a;
        if (i + 1 < items.size()) it.ai_next = &items[i + 1];
    }
    items[0].ai_addr = nullptr;
    items[2].ai_addrlen = sizeof a - 1;
    items[3].ai_family = AF_INET6;
    items[4].ai_addr = reinterpret_cast<sockaddr*>(&six);
    items[5].ai_addr = reinterpret_cast<sockaddr*>(&b);

    constexpr uint8_t expected[] = {192, 0, 2, 17, 198, 51, 100, 8};
    uint8_t buf[16];
    for (size_t cap = 0; cap < sizeof buf; ++cap) {
        std::memset(buf, 0x55, sizeof buf);
        auto count = addresses(items.data(), buf, cap);
        assert(count == (cap < 4 ? 0u : cap < 8 ? 4u : 8u));
        assert(!std::memcmp(expected, buf, count));
        for (size_t i = count; i < sizeof buf; ++i) assert(buf[i] == 0x55);
    }
    assert(!addresses(nullptr, buf, sizeof buf));

    // Exercise the real libc API with a literal, without using the network.
    size_t bytes = 99;
    assert(resolve4("192.0.2.17", buf, sizeof buf, bytes) == 0);
    assert(bytes == 4 && !std::memcmp(buf, expected, 4));
    assert(resolve4("192.0.2.17", buf, 3, bytes) == 0 && bytes == 0);
    std::puts("resolve4: AF_INET, resolver order, byte order, short buffers and numeric libc lookup OK");
}
