// SPDX-License-Identifier: GPL-3.0-or-later
#include "terminal.h"
#include "terminal_line.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <list>
#include <mutex>
#include <new>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

namespace honguo::terminal {
namespace {
constexpr unsigned maxEndpoints = 32768; // fileport::kOpenFiles, including independent slave opens
constexpr size_t chunk = 4096;
constexpr timeval timeout{5, 0};

// Fork/dup/fileport preserve a socket's inode. Never key a tty by a
// process-local fd number: the same slot can immediately become a file.
struct Entry {
    std::atomic<uint64_t> inode{0};
    std::atomic<unsigned> tag{0};
};
struct Directory {
    std::atomic<unsigned> end{0};
    std::atomic<uint64_t> foreground[maxNames]{};
    Entry entries[maxEndpoints];
};
uint64_t groupKey(int session, int group)
{
    return static_cast<uint64_t>(session) << 32 | static_cast<uint32_t>(group);
}
static_assert(std::atomic<uint64_t>::is_always_lock_free);
Directory* directory;
std::atomic<bool> hasSlaves{false};
int client = -1;
int server = -1;
int base;
SignalGroup signalGroup;
std::mutex forkLock;

struct Request {
    Endpoint target;
    Caller caller;
    Action action;
    Settings settings;
    int value;
};
struct Reply {
    Endpoint target;
    Settings settings;
    int error = 0;
};
struct Socket {
    int fd = -1;
    ~Socket() { if (fd >= 0) close(fd); }
    int release() { int out = fd; fd = -1; return out; }
};

int movePrivate(int fd)
{
    int next = fcntl(fd, F_DUPFD_CLOEXEC, base);
    int error = errno;
    close(fd);
    errno = error;
    return next;
}

// One private reply socket per request keeps clients independent. Successful
// opens return exactly one endpoint. The relay retains only its opposite end,
// so even an unannounced host death is observable as POLLHUP.
template<class T>
int transmit(int fd, const T& header, int pass, std::string_view data = {})
{
    iovec parts[] = {{const_cast<T*>(&header), sizeof header}, {const_cast<char*>(data.data()), data.size()}};
    msghdr msg{};
    msg.msg_iov = parts;
    msg.msg_iovlen = data.empty() ? 1 : 2;
    alignas(cmsghdr) unsigned char ancillary[CMSG_SPACE(sizeof(int))]{};
    if (pass >= 0) {
        msg.msg_control = ancillary;
        msg.msg_controllen = sizeof ancillary;
        auto* c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &pass, sizeof pass);
    }
    ssize_t n;
    do { n = sendmsg(fd, &msg, MSG_NOSIGNAL); } while (n < 0 && errno == EINTR);
    if (n < 0) return errno;
    return static_cast<size_t>(n) == sizeof header + data.size() ? 0 : EIO;
}

template<class T>
int receive(int fd, T& header, Socket& received, char* data = nullptr, size_t* size = nullptr)
{
    iovec parts[] = {{&header, sizeof header}, {data, size ? *size : 0}};
    alignas(cmsghdr) unsigned char ancillary[CMSG_SPACE(sizeof(int))]{};
    msghdr msg{};
    msg.msg_iov = parts;
    msg.msg_iovlen = size ? 2 : 1;
    msg.msg_control = ancillary;
    msg.msg_controllen = sizeof ancillary;
    ssize_t n;
    do { n = recvmsg(fd, &msg, MSG_CMSG_CLOEXEC); } while (n < 0 && errno == EINTR);
    if (n < 0) return errno;
    // The control buffer fits one header, including any extra descriptor
    // in its alignment padding.
    if (auto* c = CMSG_FIRSTHDR(&msg); c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
        for (size_t i = 0; CMSG_LEN((i + 1) * sizeof(int)) <= c->cmsg_len; ++i) {
            int value;
            memcpy(&value, CMSG_DATA(c) + i * sizeof(int), sizeof value);
            if (received.fd >= 0) close(value);
            else received.fd = value;
        }
    }
    if (n < static_cast<ssize_t>(sizeof header) || (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) return EIO;
    if (size) *size = static_cast<size_t>(n) - sizeof header;
    return 0;
}

int exchange(const Request& req, Reply& reply, Socket& returned, char* data = nullptr, size_t* size = nullptr)
{
    if (client < 0) return ENXIO;
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return errno;
    Socket readEnd{pair[0]}, writeEnd{pair[1]};
    if (setsockopt(readEnd.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout)) return errno;
    if (int e = transmit(client, req, writeEnd.fd)) return e;
    close(writeEnd.release());
    if (int e = receive(readEnd.fd, reply, returned, data, size)) return e;
    return reply.error;
}

struct Peer {
    int fd = -1;
    unsigned slot = 0;
    bool notified = false;

    bool matches(Endpoint target) const
    {
        return fd >= 0 && target.inode && directory->entries[slot].inode.load() == target.inode;
    }
    void drop()
    {
        if (fd < 0) return;
        directory->entries[slot].inode.store(0);
        unsigned end = directory->end.load();
        while (end && !directory->entries[end - 1].inode.load()) --end;
        directory->end.store(end);
        close(fd);
        fd = -1;
    }
    int connect(unsigned number, bool master, Endpoint& target, Socket& sent)
    {
        unsigned index = 0;
        while (index < maxEndpoints && directory->entries[index].inode.load()) ++index;
        if (index == maxEndpoints) return ENFILE;
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return errno;
        Socket local{movePrivate(pair[0])};
        sent.fd = pair[1];
        if (local.fd < 0) return errno;
        struct stat st;
        if (fstat(sent.fd, &st)) return errno;
        if (fcntl(local.fd, F_SETFL, O_NONBLOCK)) return errno;
        slot = index;
        fd = local.release();
        target = {st.st_ino, number, master};
        directory->entries[index].tag.store(number * 2 + master);
        directory->entries[index].inode.store(st.st_ino);
        if (index >= directory->end.load()) directory->end.store(index + 1);
        return 0;
    }
};

struct Pending {
    int session;
    int group;
    int signal;
};
using Signals = std::vector<Pending>;
struct Terminal {
    explicit Terminal(unsigned id) : number(id) {}
    unsigned number;
    Peer master;
    std::list<Peer> slaves;
    Discipline line;
    winsize window{};
    int session = 0, group = 0;
    unsigned owner = 0;
    bool unlocked = false, exclusive = false, closing = false;
    void foreground(int sid, int pgid)
    {
        session = sid;
        group = pgid;
        directory->foreground[number].store(groupKey(session, group));
    }
    void post(Signals& pending, int sig) const
    {
        if (session > 0 && group > 1) pending.push_back({session, group, sig});
    }
    void closeMaster(Signals& pending)
    {
        master.drop();
        for (auto& slave : slaves) slave.drop();
        slaves.clear();
        post(pending, 1); // SIGHUP when the last master alias closes
        foreground(0, 0);
    }
    void notifyReaders()
    {
        if (!line.ready()) return;
        for (auto& s : slaves) {
            // A reader consumes its token before sending Read. Another
            // open may have consumed the record first. In that case the
            // stale notification is drained once and the read retries.
            if (s.fd < 0 || s.notified) continue;
            const char byte = 1;
            ssize_t n;
            do { n = send(s.fd, &byte, 1, MSG_NOSIGNAL); } while (n < 0 && errno == EINTR);
            if (n == 1) s.notified = true;
        }
    }
    void snapshot(Reply& reply) const
    {
        reply.settings = {line.mode, window, session, group, static_cast<int>(line.available())};
    }
    int handle(const Request& req, Reply& reply, Socket& sent, Signals& pending,
               std::string_view& bytes)
    {
        const Caller& who = req.caller;
        if (req.action == Action::Master) {
            owner = who.uid;
            return master.connect(number, true, reply.target, sent);
        }
        if (req.action == Action::Slave || req.action == Action::Controlling) {
            if (closing || !unlocked) return EIO;
            if (exclusive && who.uid) return EBUSY;
            if (who.uid && who.uid != owner) return EACCES;
            auto& s = slaves.emplace_back();
            int error = s.connect(number, false, reply.target, sent);
            if (error) slaves.pop_back();
            return error;
        }
        Peer* slave = nullptr;
        if (req.target.master) {
            if (!master.matches(req.target)) return ENOTTY;
        } else {
            for (auto& s : slaves) if (s.matches(req.target)) { slave = &s; break; }
            if (!slave) return ENOTTY;
        }
        switch (req.action) {
            case Action::Grant:
                if (slave) return ENOTTY;
                owner = who.uid;
                break;
            case Action::Unlock:
                if (slave) return ENOTTY;
                unlocked = true;
                break;
            case Action::Attach:
                if (!slave || !who.session || who.session != who.pid || (session && session != who.session))
                    return EPERM;
                if (!session) foreground(who.session, who.group);
                break;
            case Action::Detach:
                if (!session || session != who.session) return ENOTTY;
                if (session != who.pid) return EPERM;
                post(pending, 1);
                foreground(0, 0);
                break;
            case Action::Group:
                if (!session || session != who.session) return ENOTTY;
                if (req.value <= 0) return EINVAL;
                foreground(session, req.value);
                break;
            case Action::Attributes:
                // The relay processes queued writes before controls in each
                // poll pass. TCSADRAIN does not wait for the emulator to draw.
                line.set(req.settings.attributes, req.value == TCSAFLUSH);
                break;
            case Action::Window:
                if (memcmp(&window, &req.settings.window, sizeof window)) {
                    window = req.settings.window;
                    post(pending, 28); // Darwin SIGWINCH
                }
                break;
            case Action::Flush: line.flush(req.value ? req.value : 3); break;
            case Action::Exclusive: exclusive = true; break;
            case Action::Shared: exclusive = false; break;
            case Action::Read:
                if (!slave || req.value <= 0) return EINVAL;
                slave->notified = false;
                if (!line.ready()) return EAGAIN;
                bytes = line.next().substr(0, std::min<size_t>(chunk, req.value));
                break;
            case Action::Get: break;
            default: return EINVAL;
        }
        return 0;
    }
};
std::list<Terminal> terminals;

Terminal* getTerminal(const Request& req)
{
    if (req.action == Action::Master) {
        unsigned number = 0;
        auto it = terminals.begin();
        while (it != terminals.end() && it->number == number) { ++number; ++it; }
        if (number == maxNames) return nullptr;
        return &*terminals.emplace(it, number);
    }
    for (auto& tty : terminals) {
        if (req.action == Action::Controlling) {
            if (tty.session && tty.session == req.caller.session) return &tty;
        } else if (req.target.number == tty.number) return &tty;
    }
    return nullptr;
}

void dispatch(Signals& pending)
{
    Request req{};
    Socket response;
    if (receive(server, req, response) || response.fd < 0) return;
    Reply reply{};
    Socket sent;
    std::string_view bytes;
    auto* tty = getTerminal(req);
    if (!tty) {
        reply.error = req.action == Action::Master ? ENOSPC :
                      req.action == Action::Controlling ? ENXIO : ENOENT;
    } else {
        if (req.action == Action::Attach) {
            for (const auto& other : terminals)
                if (&other != tty && other.session && other.session == req.caller.session)
                    reply.error = EPERM;
        }
        if (!reply.error) reply.error = tty->handle(req, reply, sent, pending, bytes);
        tty->snapshot(reply);
    }
    int rc = transmit(response.fd, reply, sent.fd, bytes);
    if (tty && req.action == Action::Read && !rc && !reply.error) tty->line.consume(bytes.size());
    if (tty) tty->notifyReaders();
}

bool transfer(int fd, short events, Discipline& line, bool master, Terminal& tty, Signals& pending)
{
    if (events & POLLNVAL) return false;
    if (events & (POLLIN | POLLHUP | POLLERR)) {
        char buf[chunk];
        ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) return false;
        if (n > 0) {
            std::string_view bytes(buf, static_cast<size_t>(n));
            if (master) line.input(bytes, [&](int sig) { tty.post(pending, sig); });
            else line.write(bytes);
        }
    }
    if (master && !line.stopped && !line.output.empty()) {
        ssize_t n = send(fd, line.output.data(), line.output.size(), MSG_NOSIGNAL);
        if (n < 0 && errno != EAGAIN && errno != EINTR) return false;
        if (n > 0) line.output.erase(0, static_cast<size_t>(n));
    }
    return true;
}

void* serve(void*)
{
    std::vector<pollfd> wait;
    Signals pending;
    for (;;) {
        wait.clear();
        wait.push_back({server, POLLIN, 0});
        for (const auto& tty : terminals) {
            bool room = tty.line.output.size() < Discipline::highWater;
            short events = room && !tty.line.inputFull() ? POLLIN : 0;
            if (!tty.line.output.empty() && !tty.line.stopped) events |= POLLOUT;
            wait.push_back({tty.master.fd, events, 0});
            for (const auto& s : tty.slaves)
                wait.push_back({s.fd, static_cast<short>(room ? POLLIN : 0), 0});
        }
        if (poll(wait.data(), wait.size(), -1) < 0) {
            if (errno == EINTR) continue;
            return nullptr;
        }
        pending.clear();
        {
            // No relay fd may escape into a forked guest or invalidate a
            // later poll entry in this batch. The only blocking operation
            // (poll) and all calls back into proc are outside this lock.
            std::lock_guard<std::mutex> guard(forkLock);
            size_t index = 1;
            for (auto& tty : terminals) {
                const short events = wait[index++].revents;
                const bool hadSlaves = !tty.slaves.empty();
                size_t next = index + tty.slaves.size();
                if (events && !transfer(tty.master.fd, events, tty.line, true, tty, pending)) {
                    tty.closeMaster(pending);
                    index = next;
                    continue;
                }
                for (auto it = tty.slaves.begin(); it != tty.slaves.end();) {
                    short ev = wait[index++].revents;
                    if (ev && !transfer(it->fd, ev, tty.line, false, tty, pending)) {
                        it->drop();
                        it = tty.slaves.erase(it);
                    } else ++it;
                }
                if (hadSlaves && tty.slaves.empty()) {
                    // Drain any final output before the master observes EOF.
                    // This stream cannot be reopened after shutdown; a new
                    // window uses a new master, as Terminal's forkpty does.
                    tty.closing = true;
                    tty.line.stopped = false;
                    tty.foreground(0, 0);
                }
                if (tty.closing && tty.line.output.empty()) shutdown(tty.master.fd, SHUT_WR);
                tty.notifyReaders();
            }
            if (wait[0].revents & POLLIN) dispatch(pending);
            terminals.remove_if([](const Terminal& tty) { return tty.master.fd < 0; });
            if (wait[0].revents & (POLLHUP | POLLERR | POLLNVAL)) return nullptr;
        }
        for (auto event : pending) signalGroup(event.session, event.group, event.signal);
    }
}

bool slaveNumber(const char* path, unsigned& number)
{
    if (strncmp(path, "/dev/pts/", 9) && strncmp(path, "/dev/ttys", 9)) return false;
    if (!path[9]) return false;
    number = 0;
    for (auto* p = path + 9; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        number = number * 10 + static_cast<unsigned>(*p - '0');
        if (number >= maxNames) return false;
    }
    return true;
}

void makeStat(struct stat& st, unsigned number, bool master)
{
    st = {};
    st.st_mode = S_IFCHR | (master ? 0666 : 0620);
    st.st_rdev = master ? makedev(5, 2) : makedev(136, number);
    st.st_dev = makedev(0, 19);
    st.st_ino = master ? 2 : number + 3;
    st.st_nlink = 1;
    st.st_blksize = 4096;
}
} // namespace

bool start(int privateBase, CreateThread create, SignalGroup deliver)
{
    if (enabled() || !create || !deliver) return false;
    void* addr = mmap(nullptr, sizeof(Directory), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (addr == MAP_FAILED) return false;
    directory = new(addr) Directory{};
    base = privateBase;
    signalGroup = deliver;
    int pair[2];
    if (!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) {
        client = movePrivate(pair[0]);
        server = movePrivate(pair[1]);
        pthread_t thread;
        if (client >= 0 && server >= 0 &&
            !setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) &&
            !fcntl(server, F_SETFL, O_NONBLOCK) && !create(&thread, nullptr, serve, nullptr)) {
            pthread_detach(thread);
            return true;
        }
        if (client >= 0) close(client);
        if (server >= 0) close(server);
        server = client = -1;
    }
    munmap(addr, sizeof(Directory));
    directory = nullptr;
    return false;
}

void beforeFork()
{
    if (server >= 0) forkLock.lock();
}

void afterFork(bool child)
{
    if (server < 0) return;
    if (child) {
        // The directory is shared. Closing inherited *relay* ends must
        // leave the first process's published endpoints untouched.
        for (const auto& tty : terminals) {
            close(tty.master.fd);
            for (const auto& s : tty.slaves) close(s.fd);
        }
        close(server);
        server = -1;
    }
    forkLock.unlock();
}

bool reserved(int fd)
{
    if (!enabled() || fd < base) return false;
    if (fd == client || fd == server) return true;
    if (server < 0) return false;
    std::lock_guard<std::mutex> guard(forkLock);
    for (const auto& tty : terminals) {
        if (tty.master.fd == fd) return true;
        for (const auto& s : tty.slaves) if (s.fd == fd) return true;
    }
    return false;
}

bool enabled() { return client >= 0; }

Endpoint find(const struct stat& st)
{
    if (!directory || !S_ISSOCK(st.st_mode)) return {};
    const unsigned count = directory->end.load();
    for (unsigned i = 0; i < count; ++i) {
        const auto& entry = directory->entries[i];
        uint64_t inode = entry.inode.load();
        if (inode && inode == st.st_ino) {
            unsigned tag = entry.tag.load();
            if (entry.inode.load() == inode) return {inode, tag / 2, (tag & 1) != 0};
        }
    }
    return {};
}

Endpoint find(int fd)
{
    struct stat st;
    return directory && directory->end.load() && !fstat(fd, &st) ? find(st) : Endpoint{};
}

bool present(unsigned number)
{
    if (!directory) return false;
    unsigned count = directory->end.load();
    for (unsigned i = 0; i < count; ++i) {
        const auto& entry = directory->entries[i];
        if (entry.inode.load() && entry.tag.load() == number * 2 + 1) return true;
    }
    return false;
}

// record_exec_image runs with the process table locked. Never make an
// RPC to the relay from there: it may be delivering SIGWINCH.
bool foreground(int session, int group)
{
    if (!directory || !directory->end.load() || session <= 1 || group <= 1) return false;
    uint64_t expected = groupKey(session, group);
    for (auto& entry : directory->foreground)
        if (entry.load(std::memory_order_relaxed) == expected) return true;
    return false;
}

bool device(const char* path)
{
    unsigned num;
    return enabled() && !strncmp(path, "/dev/", 5) &&
           (!strcmp(path, "/dev/ptmx") || !strcmp(path, "/dev/tty") || slaveNumber(path, num));
}

bool statPath(const char* path, struct stat& st)
{
    if (!enabled() || strncmp(path, "/dev/", 5)) return false;
    if (!strcmp(path, "/dev/ptmx")) makeStat(st, 0, true);
    else if (!strcmp(path, "/dev/tty")) {
        makeStat(st, 0, true);
        st.st_ino = 1;
        st.st_rdev = makedev(5, 0);
    } else {
        unsigned number;
        if (!slaveNumber(path, number) || !present(number)) return false;
        makeStat(st, number, false);
    }
    return true;
}

bool statFd(struct stat& st)
{
    auto end = find(st);
    if (!end) return false;
    makeStat(st, end.number, end.master);
    return true;
}

int openDevice(const char* path, int flags, Caller who, Endpoint& opened)
{
    if (!device(path)) { errno = ENOENT; return -1; }
    if (flags & O_DIRECTORY) { errno = ENOTDIR; return -1; }
    if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) { errno = EEXIST; return -1; }
    Request req{};
    req.caller = who;
    if (!strcmp(path, "/dev/ptmx")) req.action = Action::Master;
    else if (!strcmp(path, "/dev/tty")) req.action = Action::Controlling;
    else {
        req.action = Action::Slave;
        if (!slaveNumber(path, req.target.number)) { errno = ENOENT; return -1; }
    }
    Reply reply{};
    Socket data;
    int e = exchange(req, reply, data);
    if (e || data.fd < 0) { errno = e ? e : EIO; return -1; }
    if ((flags & O_NONBLOCK) && fcntl(data.fd, F_SETFL, O_NONBLOCK)) return -1;
    if (!(flags & O_CLOEXEC) && fcntl(data.fd, F_SETFD, 0)) return -1;
    opened = reply.target;
    if (!opened.master) hasSlaves.store(true, std::memory_order_relaxed);
    return data.release();
}

int control(Endpoint target, Action action, Caller who, Settings& settings, int value)
{
    if (!target) return ENOTTY;
    Request req{target, who, action, settings, value};
    Reply reply{};
    Socket unexpected;
    int error = exchange(req, reply, unexpected);
    if (!error) settings = reply.settings;
    return error;
}

void imported(int fd)
{
    if (fd < 0 || hasSlaves.load(std::memory_order_relaxed)) return;
    auto target = find(fd);
    if (target && !target.master) hasSlaves.store(true, std::memory_order_relaxed);
}

bool readInput(int fd, const iovec* parts, int count, ssize_t& result,
               bool (*copy)(uint64_t, const void*, size_t))
{
    if (!hasSlaves.load(std::memory_order_relaxed)) return false;
    auto target = find(fd);
    if (!target || target.master) return false;
    size_t requested = 0;
    for (int i = 0; i < count && requested < chunk; ++i)
        requested += std::min(chunk - requested, parts[i].iov_len);
    result = 0;
    if (!requested) return true;
    const int flags = fcntl(fd, F_GETFL);
    result = -1;
    if (flags < 0) return true;
    Request req{target, {}, Action::Read, {}, static_cast<int>(requested)};
    for (;;) {
        char token;
        ssize_t n = recv(fd, &token, 1, MSG_DONTWAIT);
        if (!n) { result = 0; return true; }
        if (n < 0) {
            if (errno != EAGAIN || (flags & O_NONBLOCK)) return true;
            Settings state;
            int e = control(target, Action::Get, {}, state);
            if (e) { errno = e; return true; }
            int ms = -1;
            if (!(state.attributes.c_lflag & ICANON) && !state.attributes.c_cc[VMIN])
                ms = state.attributes.c_cc[VTIME] * 100;
            pollfd p{fd, POLLIN, 0};
            int rc = poll(&p, 1, ms);
            if (rc < 0) return true;
            if (!rc) { result = 0; return true; }
            continue;
        }
        char data[chunk];
        size_t size = requested;
        Reply reply{};
        Socket unexpected;
        int e = exchange(req, reply, unexpected, data, &size);
        if (e == EAGAIN) continue;
        if (e) { errno = e; return true; }
        size_t used = 0;
        for (int i = 0; i < count && used < size; ++i) {
            size_t amount = std::min(size - used, parts[i].iov_len);
            if (!amount) continue;
            if (!copy(reinterpret_cast<uint64_t>(parts[i].iov_base), data + used, amount)) {
                errno = EFAULT;
                return true;
            }
            used += amount;
        }
        result = static_cast<ssize_t>(used);
        return true;
    }
}

} // namespace honguo::terminal
