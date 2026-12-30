// SPDX-License-Identifier: GPL-3.0-or-later
#include "log.h"
#include "shm.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

namespace {

void checkZeroed(const uint8_t* block, size_t size, size_t zeroCheckLimit)
{
    const auto* end = block + std::min(size, zeroCheckLimit);
    assert(std::all_of(block, end, [](uint8_t byte) { return byte == 0; }));
}

void checkReuse(size_t size, size_t zeroCheckLimit)
{
    auto* block = static_cast<uint8_t*>(idroid::shm::alloc_raw(size));
    std::memset(block, 0xa5, size);
    idroid::shm::free(block);
    auto* reused = static_cast<uint8_t*>(idroid::shm::alloc(size));
    assert(reused == block);
    checkZeroed(reused, size, zeroCheckLimit);
    idroid::shm::free(reused);
}

void checkConcurrentAllocations()
{
    constexpr std::array<size_t, 5> sizes{16, 48, 112, 1008, 2032};
    std::array<uint8_t*, sizes.size()> blocks{};
    for (unsigned loop = 0; loop < 512; ++loop) {
        const auto marker = static_cast<uint8_t>(getpid() + loop);
        for (size_t i = 0; i < sizes.size(); ++i) {
            blocks[i] = static_cast<uint8_t*>(idroid::shm::alloc_raw(sizes[i]));
            std::memset(blocks[i], marker, sizes[i]);
        }
        for (size_t i = 0; i < sizes.size(); ++i) {
            assert(std::all_of(blocks[i], blocks[i] + sizes[i],
                               [marker](uint8_t byte) { return byte == marker; }));
            idroid::shm::free(blocks[i]);
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    const bool qemu = argc == 2 && std::strcmp(argv[1], "--qemu-user") == 0;
    if (argc != 1 && !qemu) return 2;
    const long page = sysconf(_SC_PAGESIZE);
    assert(page >= 4096);
    // qemu-user can report success for MADV_REMOVE without reclaiming
    // pages. The allocator still clears the part before the first hole.
    const size_t zeroCheckLimit = qemu ? static_cast<size_t>(page) - 16 : SIZE_MAX;
    idroid::log_init();
    idroid::shm::init();
    for (size_t size = 32; size <= (1u << 20); size <<= 1) checkReuse(size - 16, zeroCheckLimit);

    // The large list is shared by all run sizes. Remove a run from its
    // middle, then verify that both remaining runs can still be reused.
    constexpr std::array<size_t, 3> runSizes{(2u << 20), (3u << 20), (4u << 20)};
    std::array<uint8_t*, runSizes.size()> runs{};
    for (size_t i = 0; i < runSizes.size(); ++i) {
        runs[i] = static_cast<uint8_t*>(idroid::shm::alloc_raw(runSizes[i]));
        std::memset(runs[i], 0xa5, runSizes[i]);
    }
    for (auto* block : runs) idroid::shm::free(block);
    for (const size_t i : {1, 2, 0}) {
        auto* reused = static_cast<uint8_t*>(idroid::shm::alloc(runSizes[i]));
        assert(reused == runs[i]);
        checkZeroed(reused, runSizes[i], zeroCheckLimit);
    }
    for (auto* block : runs) idroid::shm::free(block);

    std::array<pid_t, 3> children{};
    for (auto& child : children) {
        child = fork();
        assert(child >= 0);
        if (child == 0) {
            idroid::shm::reset_after_fork();
            checkConcurrentAllocations();
            _exit(0);
        }
    }
    checkConcurrentAllocations();
    for (const pid_t child : children) {
        int status = 0;
        assert(waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    std::puts("Shared arena: all size classes, zeroed reuse, exact page runs and concurrent fork OK");
}
