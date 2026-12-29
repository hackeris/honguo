// SPDX-License-Identifier: GPL-3.0-or-later
// The NCP loads fwprep with dlopen, after the initial TLS block was set up.
// Use the AArch64 dynamic TLS descriptor ABI, one G pointer per OS thread.
// On entry x28 is Go's g. Only x0 and x27 may be used as scratch registers.
.section .tbss,"awT",%nobits
.p2align 3
.type .Lhonguo_g, %tls_object
.Lhonguo_g:
    .zero 8
.size .Lhonguo_g, 8

.text
.macro go_tls_slot name, op
    .p2align 2
    .global \name
    .hidden \name
    .type \name, %function
\name:
    .cfi_startproc
    stp x1, x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset x30, -8
    adrp x0, :tlsdesc:.Lhonguo_g
    ldr x1, [x0, :tlsdesc_lo12:.Lhonguo_g]
    add x0, x0, :tlsdesc_lo12:.Lhonguo_g
    .tlsdesccall .Lhonguo_g
    blr x1
    ldp x1, x30, [sp], #16
    .cfi_restore x30
    .cfi_def_cfa_offset 0
    mrs x27, tpidr_el0
    \op x28, [x27, x0]
    ret
    .cfi_endproc
    .size \name, .-\name
.endm
go_tls_slot honguo_load_g, ldr
go_tls_slot honguo_save_g, str
.section .note.GNU-stack,"",%progbits
