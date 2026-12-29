// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual private signal readers against the OHOS libc ABI.
#include "signals.cpp"
#include "isa_compat.cpp"
#include <cassert>

int main()
{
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
