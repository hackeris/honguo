// SPDX-License-Identifier: GPL-3.0-or-later
#include "ohos/cache_exec.h"
#include "ohos/cache_pins.h"
#include "ohos/cache_late.h"
#include <thread>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <pthread.h>
#include <sys/wait.h>

using namespace honguo::cache_text;

static void *fetch(void *)
{
    assert(fault(SEGV_ACCERR, base, base));
    return nullptr;
}

static void checkIndexWindow()
{
    char path[] = "/tmp/honguo-index-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    const uint32_t word = 0xd53bd063;
    assert(pwrite(fd, &word, sizeof word, page) == sizeof word);
    struct stat st{};
    assert(!fstat(fd, &st));
    close(fd);
    uint32_t other = 42;
    const auto pc = reinterpret_cast<uintptr_t>(&other);
    IndexWindow valid, stale, truncated;
    valid.inspect(path, st.st_dev, st.st_ino, page, pc, 4);
    assert(valid.source == -1);
    int saved;
    {
        IndexWindow temporary;
        temporary.inspect(path, st.st_dev, st.st_ino, page, pc, 4, true);
        saved = temporary.source;
        assert(saved >= 0 && temporary.fileOffset == page && temporary.word(pc) == word);
    }
    assert(fcntl(saved, F_GETFD) < 0 && errno == EBADF);
    stale.inspect(path, st.st_dev, st.st_ino + 1, page, pc, 4);
    truncated.inspect(path, st.st_dev, st.st_ino, page, pc, 8);
    assert(!unlink(path));
    assert(valid.word(pc) == word);
    assert(stale.word(pc) == 42 && truncated.word(pc) == 42);
}

static void checkExec()
{
    Startup request;
    assert(!request.claim(0) && !request.claim(7));
    request.arm(7);
    assert(!request.claim(9) && request.claim(7) && !request.claim(7));
    request.arm(9);
    assert(!request.claim(7) && request.claim(9));
    constexpr size_t size = 4 * page;
    constexpr size_t stride = page / sizeof(uint32_t);
    char path[] = "/tmp/honguo-exec-XXXXXX";
    const int fd = mkstemp(path);
    assert(fd >= 0 && !ftruncate(fd, size + page));
    for (unsigned i = 1; i <= 4; ++i) {
        const uint32_t word = 0xd53bd060 + i;
        assert(pwrite(fd, &word, sizeof word, i * page) == sizeof word);
    }
    struct stat st{};
    assert(!fstat(fd, &st));
    auto *words = static_cast<uint32_t *>(mmap(reinterpret_cast<void *>(base), size, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    assert(words != MAP_FAILED && track(base, size));
    for (size_t i = 0; i < 4; ++i) assert(deferThreadRead(base + i * page, i + 1));
    finishThreadReads();
    words[stride] = 0xd53bd062;
    words[stride * 2] = 42;
    assert(!mprotect(words, size, PROT_READ));
    assert(materialize(1));
    forget(base + 2 * page, page);
    assert(!refreshCold(path, st.st_dev, st.st_ino, page, base, size, true));
    assert(!words[0] && !words[stride * 3] && publishedSinceRefresh == 1);
    assert(!refreshCold(path, st.st_dev, st.st_ino + 1, page, base, size, false, page));
    assert(!refreshCold(path, st.st_dev, st.st_ino, 2 * page, base, size, false, page));
    assert(!refreshCold(path, st.st_dev, st.st_ino, page, base + 4, size, false, page));
    assert(!words[0] && !words[stride * 3]);
    assert(!refreshCold(path, st.st_dev, st.st_ino, page, base, size, true, page));
    assert(pages[0] == Cold && words[0] == 0xd53bd061);
    assert(pages[1] == Live && words[stride] == 0xaa1203e2);
    assert(pages[2] == Absent && words[stride * 2] == 42);
    assert(pages[3] == Cold && words[stride * 3] == 0xd53bd064);
    close(fd);
    assert(!unlink(path));
    assert(!refreshCold(path, st.st_dev, st.st_ino, page, base, size, false, page));
    assert(materialize(3) && words[stride * 3] == 0xaa1203e4);
    reset();
    assert(!publishedSinceRefresh);
    assert(!munmap(words, size));
}

static void checkLinkEdit()
{
    constexpr size_t size = 32ull << 20;
    auto &view = honguo::cache_read::linkEdit;
    char path[] = "/tmp/honguo-XXXXXX.dyldlinkedit";
    const int fd = mkstemps(path, sizeof(".dyldlinkedit") - 1);
    assert(fd >= 0 && !ftruncate(fd, size + page));
    struct stat st{};
    assert(!fstat(fd, &st));
    const uint32_t marker = 0x1443;
    assert(pwrite(fd, &marker, sizeof marker, page) == sizeof marker);
    close(fd);
    auto *window = static_cast<const volatile uint32_t *>(mmap(reinterpret_cast<void *>(base), size,
        PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    assert(window != MAP_FAILED && !*window);
    view.remember("other", st, base, size, page);
    view.remember(path, st, base, page, page);
    view.remember(path, st, base + 1, size, page);
    assert(!view.length);
    view.remember(path, st, base, size, page * 2);
    assert(!view.refresh() && !*window);
    view.remember(path, st, base, size, page);
    forget(base - page, page);
    forget(base + size, page);
    assert(view.length == size);
    assert(!fault(SEGV_ACCERR, base, base));
    forget(base + size - page, page);
    assert(!view.length && !view.refresh() && !*window);
    view.remember(path, st, base, size, page);
    assert(!view.refresh() && *window == marker);
    assert(!unlink(path) && !view.refresh() && *window == marker);
    reset();
    assert(!view.length && !munmap(reinterpret_cast<void *>(base), size));
}

static void checkLargeRun()
{
    constexpr auto size = minColdRun * 2;
    char path[] = "/tmp/honguo-run-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && !ftruncate(fd, size));
    const uint8_t value = 34;
    for (size_t i = 0; i < size; i += page)
        assert(pwrite(fd, &value, 1, i) == 1);
    struct stat st{};
    assert(!fstat(fd, &st));
    close(fd);
    auto *memory = static_cast<uint8_t *>(mmap(reinterpret_cast<void *>(base), size, PROT_READ,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    assert(memory != MAP_FAILED && track(base, size));
    forget(base + minColdRun, page);
    assert(!refreshCold(path, st.st_dev, st.st_ino, 0, base, size, true));
    for (size_t i = 0; i < size; i += page) assert(memory[i] == (i < minColdRun ? value : 0));
    assert(!unlink(path) && !munmap(memory, size));
    reset();
}

static void checkLater()
{
    Later trigger;
    constexpr uint64_t target = Later::delay + 32;
    trigger.arm(41, 32);
    assert(!trigger.claim(41, target - 1));
    assert(!trigger.claim(42, target));
    assert(!trigger.claim(41, target)); // A fork discarded its copy of the deadline.
    trigger.arm(41, 32);
    assert(trigger.claim(41, target));
    assert(!trigger.claim(41, target));
    trigger.arm(61, 0);
    trigger.reset();
    assert(!trigger.claim(61, target));

    trigger.arm(41, 32);
    std::atomic<unsigned> winners{0};
    std::thread work[12];
    for (auto &thread : work) thread = std::thread([&] {
        if (trigger.claim(41, target)) ++winners;
    });
    for (auto &thread : work) thread.join();
    assert(winners == 1);
    assert(!trigger.claim(41, 31 + Later::finalDelay));
    assert(trigger.claim(41, 32 + Later::finalDelay) == 2);
    assert(!trigger.claim(41, 32 + Later::finalDelay));
    trigger.arm(41, 0);
    assert(trigger.claim(41, Later::finalDelay) == 1);
    assert(!trigger.claim(41, Later::finalDelay * 2));

    constexpr auto size = minColdRun;
    auto &files = honguo::cache_pins::files;
    char path[] = "/tmp/honguo-pinned-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0 && !ftruncate(fd, size));
    assert(files.keep(fd, 32) < 0); // No writable aliases.
    const uint8_t value = 94;
    for (size_t i = 0; i < size; i += page)
        assert(pwrite(fd, &value, 1, i) == 1);
    struct stat st{};
    assert(!fstat(fd, &st));
    close(fd);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    assert(fd >= 0 && !unlink(path));
    int pinned = files.keep(fd, 32);
    assert(files.any() && pinned >= 32 && files.owns(pinned) && !files.owns(fd) && !files.owns(-1));
    close(fd);
    auto *memory = static_cast<const volatile uint8_t *>(mmap(reinterpret_cast<void *>(base), size,
        PROT_READ, MAP_PRIVATE | MAP_FIXED_NOREPLACE, pinned, 0));
    assert(memory != MAP_FAILED && track(base, size));
    std::atomic<int> reads{0};
    std::atomic<bool> running{true};
    std::thread reader([&] {
        while (running.load()) {
            for (size_t i = 0; i < size; i += page) assert(memory[i] == value);
            ++reads;
        }
    });
    while (!reads.load()) sched_yield();
    for (int pass = 0; pass < 15; ++pass) {
        Guard guard;
        assert(!refreshCold(path, st.st_dev, st.st_ino, 0, base, size, true, minColdRun, pinned));
    }
    running.store(false);
    reader.join();
    assert(fcntl(pinned, F_GETFD) == FD_CLOEXEC);
    files.reset();
    assert(!files.any() && !files.owns(pinned));
    assert(fcntl(pinned, F_GETFD) == -1 && errno == EBADF);
    reset();
    assert(!munmap(reinterpret_cast<void *>(base), size));
}

static void checkPackSources()
{
    PackSources sources;
    const int fd = memfd_create("pack-source", MFD_CLOEXEC);
    assert(fd >= 0 && !ftruncate(fd, page * 3));
    const uint32_t value = 0x1234;
    assert(pwrite(fd, &value, sizeof value, page + 4) == sizeof value);
    struct stat st{};
    assert(!fstat(fd, &st));
    uint32_t actual = 0;
    sources.remember(-1, base, page, st.st_dev, st.st_ino, page);
    assert(!sources.read(&actual, base + 4, sizeof actual));
    sources.remember(fd, base, page, st.st_dev, st.st_ino, page);
    sources.remember(fd, base, page, st.st_dev, st.st_ino, 0);
    assert(!sources.read(&actual, base - 4, sizeof actual));
    assert(!sources.read(&actual, base + page - 1, sizeof actual));
    assert(sources.read(&actual, base + 4, sizeof actual) && actual == value);
    assert(lseek(fd, 0, SEEK_CUR) == 0);
    assert(!ftruncate(fd, page));
    assert(!sources.read(&actual, base, sizeof actual));
    close(fd);
    sources.reset();
    assert(!sources.read(&actual, base, sizeof actual));
}

static void checkPacked()
{
    constexpr size_t count = 7;
    constexpr size_t start = Pack::span * 2;
    constexpr uintptr_t at = base + start * page;
    auto *guest = static_cast<uint8_t *>(mmap(reinterpret_cast<void *>(at), count * page, PROT_READ,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    assert(guest != MAP_FAILED);
    Pack sample;
    uint8_t *original = nullptr;
    auto fill = [&](uint8_t *data) {
        original = data;
        for (unsigned i = 0; i < count; ++i) memset(data + i * page, i + 1, page);
        return !mprotect(data, count * page, PROT_READ);
    };
    assert(!sample.append(start, 0, fill));
    assert(!sample.append(start - 1, 2, fill));
    assert(!sample.append(start, count, [](uint8_t *) { return false; }));
    assert(sample.append(start, count, fill));
    size_t first = 0;
    auto eligible = [&](size_t i) { return i != start + 2 && i != start + 5; };
    assert(!sample.activate(start + 2, first, eligible));
    assert(sample.activate(start + 4, first, eligible) == 2 && first == start + 3);
    assert(guest[4 * page] == 5 && guest[3 * page] == 4);
    assert(!guest[0] && !guest[2 * page] && !guest[5 * page]);
    // A host allocation reuses the moved pages. It belongs to neither
    // the original cache nor the guest. Reset must leave it untouched.
    auto *reused = original + 3 * page;
    assert(mmap(reused, 2 * page, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == reused);
    reused[0] = 96;
    assert(!sample.activate(start + 3, first, eligible));
    assert(sample.activate(start, first, eligible) == 2 && first == start);
    assert(sample.activate(start + 6, first, eligible) == 1 && first == start + 6);
    assert(guest[0] == 1 && guest[6 * page] == 7);
    sample.reset();
    sample.reset();
    assert(!sample.containsWindow(start) && reused[0] == 96);
    assert(!munmap(reused, 2 * page));
    assert(!munmap(guest, count * page));
}

static void checkRuns()
{
    constexpr auto begin = base + 60 * page;
    auto *p = static_cast<uint32_t *>(mmap(reinterpret_cast<void *>(begin), 6 * page,
        PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    assert(p != MAP_FAILED && track(begin, 6 * page));
    for (size_t i = 0; i < 6; ++i) {
        assert(deferThreadRead(begin + i * page, 5));
        p[i * page / 4] = 0xd53bd065;
    }
    finishThreadReads();
    p[page / 4] = 0;
    assert(!materialize(60, 2) && pages[60] == Cold && pages[61] == Cold);
    assert(p[0] == 0xd53bd065);
    p[page / 4] = 0xd53bd065;
    assert(!mprotect(p, 6 * page, PROT_READ));
    for (unsigned i = 60; i < 66; ++i)
        for (unsigned j = 0; j < shareAfter; ++j) history->touch(i);
    forget(begin + 2 * page, page);
    const auto before = history->warmed.load();
    {
        Guard guard;
        warm();
    }
    assert(history->warmed.load() == before + 5);
    for (size_t i = 0; i < 6; ++i) {
        assert(pages[60 + i] == (i == 2 ? Absent : Packed));
        assert(p[i * page / 4] == 0xd53bd065);
    }
    // One fetch per run. The bitmap boundary at page 64 splits the last pair.
    for (size_t i : {0, 3, 4})
        assert(fault(SEGV_ACCERR, begin + i * page, begin + i * page));
    for (size_t i = 0; i < 6; ++i) {
        assert(pages[60 + i] == (i == 2 ? Absent : Live));
        assert(p[i * page / 4] == (i == 2 ? 0xd53bd065 : 0xaa1203e5));
    }
    reset();
    assert(!munmap(p, 6 * page));
}

int main()
{
    checkIndexWindow();
    reset();
    checkExec();
    checkLargeRun();
    checkLinkEdit();
    checkLater();
    assert(!eligible(base - page, page) && !eligible(base + extent, page));
    assert(!eligible(base, UINT64_MAX) && !eligible(base + 1, page));
    assert(!track(base, page - 1) && !track(base, 0));
    // Cold pages retain the file contents after MADV_DONTNEED.
    int fd = memfd_create("cache-text-test", MFD_CLOEXEC);
    assert(fd >= 0 && !ftruncate(fd, 2 * page));
#if defined(__x86_64__)
    // Only the two callable stubs depend on the test runner's ISA.
    // The data at +8 still checks the guest's ARM64 instruction fixups.
    const uint32_t first[] = {0x00002ab8, 0x9090c300, 0xd53bd065, 0xd53bd065}; // mov eax,42; ret
    const uint32_t next[] = {0x00004db8, 0x9090c300, 0xd53bd063}; // mov eax,77; ret
#else
    const uint32_t first[] = {0x52800540, 0xd65f03c0, 0xd53bd065, 0xd53bd065}; // mov w0,#42; ret; TSD; literal
    const uint32_t next[] = {0x528009a0, 0xd65f03c0, 0xd53bd063}; // mov w0,#77; ret; TSD
#endif
    assert(pwrite(fd, first, sizeof first, 0) == sizeof first);
    assert(pwrite(fd, next, sizeof next, page) == sizeof next);
    auto *memory = static_cast<uint32_t *>(mmap(reinterpret_cast<void *>(base), 2 * page,
        PROT_READ, MAP_PRIVATE | MAP_FIXED_NOREPLACE, fd, 0));
    close(fd);
    assert(memory == reinterpret_cast<uint32_t *>(base));
    assert(!fault(SEGV_ACCERR, base, base));
    assert(track(base, 2 * page));
    assert(!deferThreadRead(base - 4, 3) && !deferThreadRead(base + page * 2, 3));
    assert(!deferThreadRead(base + 1, 3) && !deferThreadRead(base + 8, 31));
    assert(deferThreadRead(base + page + 8, 3) && deferThreadRead(base + 8, 5));
    assert(deferThreadRead(base + 8, 5));
    finishThreadReads();
    assert(readCount == 2);
    uint32_t wrong[page / 4]{};
    assert(!translateThreadReads(base, wrong));
    assert(!fault(SEGV_MAPERR, base, base) && !fault(SEGV_ACCERR, base, base + page));
    assert(!fault(SEGV_ACCERR, base + 1, base + 1));
    assert(!fault(SEGV_ACCERR, base + 2 * page, base + 2 * page));
    pthread_t threads[4];
    for (auto &thread : threads) assert(pthread_create(&thread, nullptr, fetch, nullptr) == 0);
    for (auto thread : threads) assert(pthread_join(thread, nullptr) == 0);
    assert(pages[0] == Live && pages[1] == Cold);
    assert(memory[2] == 0xaa1203e5 && memory[3] == 0xd53bd065);
    assert(memory[page / 4 + 2] == 0xd53bd063);
    release_reads(base, page * 2);
    auto call = reinterpret_cast<int (*)()>(memory);
    assert(call() == 42);
    forget(base - 1, 2);
    assert(!fault(SEGV_ACCERR, base, base) && pages[1] == Cold);
    Session session(true, true);
    session.child();
    assert(history);
    auto second = reinterpret_cast<int (*)()>(memory + page / 4);
    for (unsigned i = 0; i <= shareAfter; ++i) {
        pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            if (i < shareAfter) {
                assert(pages[1] == Cold);
                assert(fault(SEGV_ACCERR, base + page, base + page));
            } else {
                assert(pages[1] == Packed);
                assert(fault(SEGV_ACCERR, base + page, base + page));
                assert(pages[1] == Live);
            }
            assert(second() == 77 && memory[page / 4 + 2] == 0xaa1203e3);
            _exit(0);
        }
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
        Guard guard;
        warm();
        assert(pages[1] == (i + 1 >= shareAfter ? Packed : Cold));
    }
    assert(pages[1] == Packed);
    assert(history->copies == shareAfter && history->repeats == shareAfter - 1 && history->warmed == 1);
    forget(base + page, UINT64_MAX);
    for (unsigned i = 0; i < shareAfter; ++i) history->touch(0);
    {
        Guard guard;
        warm();
    }
    assert(pages[0] == Absent && history->warmed == 1);
    reset();
    assert(!readCount && !threadReads);
    assert(!fault(SEGV_ACCERR, base + page, base + page));
    assert(munmap(memory, page * 2) == 0);
    history->observe = false;
    const auto previous = history->copies.load();
    const auto repeats = history->repeats.load();
    checkPackSources();
    checkPacked();
    checkRuns(); // Hot ranges still become executable without diagnostics.
    assert(history->copies == previous && history->repeats == repeats);
    puts("cache text: concurrent publication, sibling reuse and revocation OK");
}
