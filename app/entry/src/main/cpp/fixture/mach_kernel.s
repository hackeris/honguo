.text
.globl _mach_msg
.globl _honguo_mach_trap
.globl _honguo_mach_trampoline
.p2align 2
_mach_msg:
    mov x16, #-31
_honguo_mach_trap:
    svc #0x80
mach_return:
    ret

_honguo_mach_trampoline:
    stp x16, x30, [sp, #-144]!
    adrp x17, message_handler@PAGE
    ldr x17, [x17, message_handler@PAGEOFF]
    mov x7, x16
    blr x17
    ldp x16, x30, [sp], #144
    b mach_return

.data
.p2align 3
message_handler:
    .quad 0
