// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual private signal readers against the OHOS libc ABI.
#include "signals.cpp"
#include "isa_compat.cpp"
#include <cassert>

static uint64_t functionPointer(uint64_t address)
{
    asm(".arch_extension pauth\n paciza %0" : "+r"(address));
    return address;
}

static void macSignalEntry()
{
    const auto low = idroid::vm::kGuestLo, high = idroid::vm::guest_hi();
    const auto handler = functionPointer(low + 0x200);
    for (auto entry : {low, high - 4}) {
        idroid::GuestSigAction action{handler, functionPointer(entry), 0, 0x400};
        assert(idroid::mac_signal_entry(action));
        assert(action.handler == handler && action.tramp == entry);
    }
    for (auto entry : {low - 4, low + 1, high}) {
        idroid::GuestSigAction action{handler, functionPointer(entry), 0, 0x400};
        assert(!idroid::mac_signal_entry(action));
    }
    for (uint64_t disposition : {0, 1}) {
        idroid::GuestSigAction action{disposition, 0, 0, 0};
        assert(idroid::mac_signal_entry(action));
    }
}

int main()
{
    macSignalEntry();
    mcontext_t m{};
    auto *start = reinterpret_cast<uint8_t *>(m.__reserved);
    auto *first = new (start) _aarch64_ctx{0x12345678, 32};
    auto *fp = new (start + 32) fpsimd_context{};
    fp->head = {FPSIMD_MAGIC, sizeof *fp};
    auto *syndrome = new (start + 32 + sizeof *fp) esr_context{};
    syndrome->head = {ESR_MAGIC, sizeof *syndrome};
    syndrome->esr = 0x9000004f;
    assert(idroid::find_fpsimd(m) == fp);
    assert(idroid::isa_compat::fp_context(m) == fp);
    assert(idroid::find_esr(m) == syndrome->esr);
    for (unsigned size : {0u, 8u, 17u, 4096u, 4112u}) {
        first->size = size;
        assert(!idroid::find_fpsimd(m));
        assert(!idroid::isa_compat::fp_context(m));
        assert(!idroid::find_esr(m));
    }
    first->size = sizeof m.__reserved - sizeof *syndrome;
    memcpy(start + first->size, syndrome, sizeof *syndrome);
    assert(idroid::find_esr(m) == syndrome->esr);
    puts("signal frame: byte offsets, FPSIMD, ESR, invalid sizes and exact end OK");
}
