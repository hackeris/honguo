// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "panel_socket.h"
#include <algorithm>
#include <chrono>
#include <iconv.h>
#include <memory>
#include <poll.h>

namespace honguo::panel {

// guest/panel/mac-input.c, one command per private Aqua socket. Use the
// panel's UID check here too. Never perform these waits on the UI thread.
class Aqua {
    using Clock = std::chrono::steady_clock;
    int fd;
    Clock::time_point deadline;
    static constexpr const char *utf16 = __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ ? "UTF-16LE" : "UTF-16BE";

    bool transfer(uint8_t *p, size_t size, bool writing)
    {
        while (fd >= 0 && size) {
            auto remaining = deadline - Clock::now();
            if (remaining <= Clock::duration::zero()) return false;
            const ssize_t n = writing ? send(fd, p, size, MSG_NOSIGNAL | MSG_DONTWAIT) :
                                        recv(fd, p, size, MSG_DONTWAIT);
            if (n > 0) {
                p += n;
                size -= n;
                continue;
            }
            if (!n) return false;
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
            const short event = writing ? POLLOUT : POLLIN;
            pollfd item{fd, event, 0};
            const auto ms = std::chrono::ceil<std::chrono::milliseconds>(remaining);
            const int ready = poll(&item, 1, static_cast<int>(ms.count()));
            if (ready < 0 && errno == EINTR) continue;
            if (ready <= 0 || !(item.revents & event)) return false;
        }
        return !size;
    }

    // Preserve NULs, byte order marks and supplementary characters. Reject
    // malformed text before changing either clipboard. ArkTS uses UTF-16.
    static int convert(const char *to, const char *from, const void *source, size_t bytes,
                       void *target, size_t capacity)
    {
        iconv_t codec = iconv_open(to, from);
        if (codec == (iconv_t)-1) return 0;
        char *in = static_cast<char *>(const_cast<void *>(source));
        char *out = static_cast<char *>(target);
        size_t space = capacity;
        const size_t result = iconv(codec, &in, &bytes, &out, &space);
        const bool overflow = result == size_t(-1) && errno == E2BIG;
        iconv_close(codec);
        if (overflow) return -1;
        return (result || bytes) ? 0 : static_cast<int>(capacity - space);
    }

    int replyLength()
    {
        uint8_t reply[2];
        if (!transfer(reply, sizeof reply, false)) return noAgent;
        const int bytes = reply[0] * 256 + reply[1];
        return bytes == 0xffff ? -1 : bytes;
    }

public:
    static constexpr size_t textLimit = 65534;
    static constexpr int noAgent = -2;

    explicit Aqua(const std::string &path, int timeoutMs)
        : fd(connectLocal(path)), deadline(Clock::now() + std::chrono::milliseconds(timeoutMs)) {}
    Aqua(const Aqua &) = delete;
    Aqua &operator=(const Aqua &) = delete;
    ~Aqua() { if (fd >= 0) close(fd); }

    // U owns a connection until the keyboard closes. EOF also reports a
    // layout change initiated from inside macOS. No text goes over U.
    bool beginUnicode()
    {
        uint8_t command = 'U', reply;
        return transfer(&command, 1, true) && transfer(&reply, 1, false) && reply == 'U';
    }

    bool active() const
    {
        if (fd < 0) return false;
        uint8_t byte;
        ssize_t n;
        do n = recv(fd, &byte, 1, MSG_DONTWAIT | MSG_PEEK); while (n < 0 && errno == EINTR);
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    }

    void cancel() { if (fd >= 0) shutdown(fd, SHUT_RDWR); }

    // Height divided by main display height in units of 1/65535.
    // A zero height means hidden. A missing reply must keep direct input.
    int menuHeight()
    {
        uint8_t command = 'M', reply[2];
        if (!transfer(&command, 1, true) || !transfer(reply, sizeof reply, false)) return -1;
        return reply[0] * 256 + reply[1];
    }

    // As in GuestClipboard.exchangeMac, -1 oversized, 0 no text/rejected,
    // positive on success. Distinguish transport failure so an early desktop
    // can tell the user to retry. An empty push must never become a read.
    int putText(const std::u16string &text)
    {
        if (text.empty()) return 0;
        if (text.size() > textLimit) return -1;
        std::string packet(3 + std::min(textLimit, text.size() * 3), '\0');
        const int len = convert("UTF-8", utf16, text.data(), text.size() * sizeof(char16_t),
                                packet.data() + 3, packet.size() - 3);
        if (len <= 0) return len;
        packet[0] = 'P';
        packet[1] = static_cast<char>(len >> 8);
        packet[2] = static_cast<char>(len & 255);
        if (!transfer(reinterpret_cast<uint8_t *>(packet.data()), len + 3, true)) return noAgent;
        const int ack = replyLength();
        return ack < 0 ? ack : ack == len;
    }

    int getText(std::u16string &text)
    {
        uint8_t command = 'G';
        if (!transfer(&command, 1, true)) return noAgent;
        const int len = replyLength();
        if (len <= 0) return len;
        std::string bytes(len, '\0');
        if (!transfer(reinterpret_cast<uint8_t *>(bytes.data()), len, false)) return noAgent;
        std::u16string decoded(len, 0);
        const int size = convert(utf16, "UTF-8", bytes.data(), bytes.size(),
                                 decoded.data(), decoded.size() * sizeof(char16_t));
        if (size <= 0) return 0;
        decoded.resize(size / sizeof(char16_t));
        text.swap(decoded);
        return 1;
    }
};

// All methods are called under the panel mutex. Only the worker performs
// the handshake. Closing while it is queued or waiting invalidates its reply.
class UnicodeSource {
    uint64_t generation = 0;
    std::shared_ptr<Aqua> peer;
    bool ready = false;

public:
    uint64_t reset()
    {
        if (peer) peer->cancel();
        peer.reset();
        ready = false;
        return ++generation;
    }

    std::shared_ptr<Aqua> connect(uint64_t ticket, const std::string &path)
    {
        if (!ticket || ticket != generation || peer) return {};
        return peer = std::make_shared<Aqua>(path, 3000);
    }

    bool active() const { return ready && peer && peer->active(); }

    bool confirm(uint64_t ticket, bool success)
    {
        if (!ticket || ticket != generation) return false;
        ready = success;
        if (active()) return true;
        reset();
        return false;
    }
};

} // namespace honguo::panel
