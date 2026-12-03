.text
.globl _write
.globl _honguo_write_trap
.globl _honguo_write_trampoline
.p2align 2
_write:
    mov x16, #4
_honguo_write_trap:
    svc #0x80
write_return:
    b.cc 1f
    mov x0, #-1
1:
    ret

_honguo_write_trampoline:
    // Leave the caller's 128-byte red zone untouched.
    stp x16, x30, [sp, #-144]!
    adrp x17, output_handler@PAGE
    ldr x17, [x17, output_handler@PAGEOFF]
    mov x3, x16
    blr x17
    ldp x16, x30, [sp], #144
    cmp x0, #0
    b.lt 2f
    adds xzr, xzr, xzr
    b write_return
2:
    neg x0, x0
    mov x1, xzr
    subs xzr, xzr, xzr
    b write_return

.data
.p2align 3
output_handler:
    .quad 0
