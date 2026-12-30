// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
// netdb defines a legacy hostent alias which collides with bsd_net's
// variable for the SO_REUSEADDR flag. Do not export this macro.
#pragma push_macro("h_addr")
#include <netdb.h>
#pragma pop_macro("h_addr")
#include <netinet/in.h>

namespace honguo::net {

// net.idroid.resolve4 returns whole IPv4 addresses in resolver order, in
// network byte order. This is the same AF_INET/TCP query as dnsproxyd.
// Leave the network selection and any private DNS policy to HarmonyOS.
// No direct DNS fallback on errors, including a negative answer.
inline size_t addresses(const addrinfo* first, uint8_t* dst, size_t cap)
{
    size_t bytes = 0;
    for (auto* item = first; item && cap - bytes >= sizeof(in_addr); item = item->ai_next) {
        if (item->ai_family != AF_INET || !item->ai_addr || item->ai_addrlen < sizeof(sockaddr_in) ||
            item->ai_addr->sa_family != AF_INET) continue;
        const auto* v4 = reinterpret_cast<const sockaddr_in*>(item->ai_addr);
        std::memcpy(dst + bytes, &v4->sin_addr, sizeof(in_addr));
        bytes += sizeof(in_addr);
    }
    return bytes;
}

inline int resolve4(const char* name, uint8_t* dst, size_t cap, size_t& bytes)
{
    bytes = 0;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* answer = nullptr;
    int status = getaddrinfo(name, nullptr, &hints, &answer);
    if (status != 0) return status;
    if (answer) {
        bytes = addresses(answer, dst, cap);
        freeaddrinfo(answer);
    }
    return 0;
}

} // namespace honguo::net
