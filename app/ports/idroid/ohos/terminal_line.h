// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <string>
#include <string_view>
#include <termios.h>

namespace honguo::terminal {

inline termios initialAttributes()
{
    termios t{};
    t.c_iflag = ICRNL | IXON | IUTF8;
    t.c_oflag = OPOST | ONLCR;
    t.c_cflag = CREAD | CS8;
    t.c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHOCTL | ECHOKE | IEXTEN;
    t.c_cc[VINTR] = 3;
    t.c_cc[VQUIT] = 28;
    t.c_cc[VERASE] = 127;
    t.c_cc[VKILL] = 21;
    t.c_cc[VEOF] = 4;
    t.c_cc[VMIN] = 1;
    t.c_cc[VSTART] = 17;
    t.c_cc[VSTOP] = 19;
    t.c_cc[VSUSP] = 26;
    t.c_cc[VREPRINT] = 18;
    t.c_cc[VWERASE] = 23;
    t.c_cc[VLNEXT] = 22;
    cfsetispeed(&t, B38400);
    cfsetospeed(&t, B38400);
    return t;
}

// Only the relay thread touches the queues. A short read consumes part
// of one cooked line. ^D on an empty line is a single zero-byte read,
// distinct from loss of the master and from a zero byte in raw mode.
struct Discipline {
    static constexpr size_t highWater = 65536;
    static constexpr size_t lineLimit = 4096;
    termios mode = initialAttributes();
    std::string output;
    bool stopped = false;

    size_t available() const { return queued; }
    bool ready() const { return !records.empty(); }
    bool inputFull() const { return queued + records.size() >= highWater; }
    std::string_view next() const { return ready() ? std::string_view(records.front()) : std::string_view{}; }
    void consume(size_t count)
    {
        if (!ready()) return;
        size_t used = std::min(count, records.front().size());
        queued -= used;
        if (used == records.front().size()) records.pop_front();
        else records.front().erase(0, used);
    }
    void flush(int which)
    {
        if (which & 1) {
            records.clear();
            pending.clear();
            queued = 0;
            literal = false;
        }
        if (which & 2) output.clear();
    }
    void set(const termios& next, bool discard)
    {
        if (discard) flush(1);
        else if ((mode.c_lflag & ICANON) && !(next.c_lflag & ICANON) && !pending.empty()) publish();
        if (!(next.c_iflag & IXON)) stopped = false;
        if (!(next.c_lflag & IEXTEN)) literal = false;
        mode = next;
    }

    void write(std::string_view bytes)
    {
        if (!(mode.c_oflag & OPOST)) {
            output.append(bytes);
            return;
        }
        for (uint8_t ch : bytes) {
            if (ch == '\n') {
                if (mode.c_oflag & ONLCR) output += '\r';
                if (mode.c_oflag & (ONLCR | ONLRET)) column = 0;
            } else if (ch == '\r') {
                if ((mode.c_oflag & ONOCR) && column == 0) continue;
                column = 0;
            } else if (ch == '\b') {
                if (column) --column;
            } else if (ch == '\t') {
                const unsigned tabs = 8 - (column & 7);
                column += tabs;
                if ((mode.c_oflag & TABDLY) == TAB3) {
                    output.append(tabs, ' ');
                    continue;
                }
            } else if (ch >= 32 && ch != 127 && !continuation(ch)) {
                ++column;
            }
            output += static_cast<char>(ch);
        }
    }

    template<class Signal>
    void input(std::string_view bytes, Signal signal)
    {
        for (uint8_t ch : bytes) {
            if (mode.c_iflag & ISTRIP) ch &= 0x7f;
            if (literal) {
                literal = false;
                accept(ch);
                continue;
            }
            if (ch == '\r') {
                if (mode.c_iflag & IGNCR) continue;
                if (mode.c_iflag & ICRNL) ch = '\n';
            } else if (ch == '\n' && (mode.c_iflag & INLCR)) ch = '\r';

            if (mode.c_iflag & IXON) {
                if (matches(VSTOP, ch)) { stopped = true; continue; }
                if (matches(VSTART, ch)) { stopped = false; continue; }
                if (mode.c_iflag & IXANY) stopped = false;
            }
            if (mode.c_lflag & ISIG) {
                // Darwin SIGINT, SIGQUIT and SIGTSTP.
                int sig = matches(VINTR, ch) ? 2 : matches(VQUIT, ch) ? 3 : matches(VSUSP, ch) ? 18 : 0;
                if (sig) {
                    if (!(mode.c_lflag & NOFLSH)) flush(3);
                    stopped = false;
                    echo(ch);
                    signal(sig);
                    continue;
                }
            }
            if ((mode.c_lflag & IEXTEN) && matches(VLNEXT, ch)) {
                literal = true;
                if (mode.c_lflag & ECHO) write("^\b");
                continue;
            }
            if (mode.c_lflag & ICANON) {
                if (matches(VERASE, ch)) { erase(ch); continue; }
                if (matches(VKILL, ch)) {
                    if ((mode.c_lflag & (ECHOE | ECHOKE)) == (ECHOE | ECHOKE)) {
                        while (!pending.empty()) erase(ch);
                    } else {
                        pending.clear();
                        echo(ch);
                        if ((mode.c_lflag & (ECHO | ECHOK)) == (ECHO | ECHOK)) write("\n");
                    }
                    continue;
                }
                if ((mode.c_lflag & IEXTEN) && matches(VWERASE, ch)) {
                    while (!pending.empty() && blank()) erase(ch);
                    while (!pending.empty() && !blank()) erase(ch);
                    continue;
                }
                if ((mode.c_lflag & IEXTEN) && matches(VREPRINT, ch)) {
                    if (mode.c_lflag & ECHO) {
                        echo(ch);
                        write("\n");
                        for (uint8_t c : pending) echo(c);
                    }
                    continue;
                }
                if (matches(VEOF, ch)) { publish(); continue; }
                if (ch == '\n' || matches(VEOL, ch) || ((mode.c_lflag & IEXTEN) && matches(VEOL2, ch))) {
                    pending += static_cast<char>(ch);
                    echo(ch);
                    publish();
                    continue;
                }
            }
            accept(ch);
        }
    }

private:
    std::deque<std::string> records;
    std::string pending;
    size_t queued = 0;
    unsigned column = 0;
    bool literal = false;

    void publish()
    {
        queued += pending.size();
        records.emplace_back();
        records.back().swap(pending);
    }
    bool matches(int index, uint8_t ch) const { return ch && mode.c_cc[index] == ch; }
    bool blank() const { return pending.back() == ' ' || pending.back() == '\t'; }
    bool continuation(uint8_t ch) const { return (mode.c_iflag & IUTF8) && (ch & 0xc0) == 0x80; }
    bool caret(uint8_t ch) const
    {
        return (mode.c_lflag & ECHOCTL) && ((ch < 32 && ch != '\n' && ch != '\t') || ch == 127);
    }
    void echo(uint8_t ch)
    {
        if (!(mode.c_lflag & ECHO) && !(ch == '\n' && (mode.c_lflag & ICANON) && (mode.c_lflag & ECHONL)))
            return;
        char chars[] = {'^', static_cast<char>(ch ^ 64), static_cast<char>(ch)};
        write(caret(ch) ? std::string_view(chars, 2) : std::string_view(chars + 2, 1));
    }
    void erase(uint8_t command)
    {
        if (pending.empty()) return;
        size_t at = pending.size() - 1;
        while (at && continuation(pending[at])) --at;
        uint8_t removed = pending[at];
        pending.resize(at);
        if (!(mode.c_lflag & ECHO)) return;
        if (!(mode.c_lflag & ECHOE)) { echo(command); return; }
        // Erase one codepoint. Combining and double-width glyph cells
        // depend on the emulator font and are not measured by the relay.
        if (caret(removed)) write("\b \b");
        write("\b \b");
    }
    void accept(uint8_t ch)
    {
        if (mode.c_lflag & ICANON) {
            if (pending.size() >= lineLimit - 1) return;
            pending += static_cast<char>(ch);
        } else {
            if (records.empty() || records.back().empty()) records.emplace_back();
            records.back() += static_cast<char>(ch);
            ++queued;
        }
        echo(ch);
    }
};

} // namespace honguo::terminal
