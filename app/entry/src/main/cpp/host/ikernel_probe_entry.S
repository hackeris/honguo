.section .rodata.ikernel_probe,"a",%progbits
.balign 4
.global ikernel_probe_code
.hidden ikernel_probe_code
.global ikernel_probe_code_end
.hidden ikernel_probe_code_end
.type ikernel_probe_code, %object

// x0 selects the fixture request. x1 supplies a harmless host syscall number.
// x2 sets the initial carry to the opposite of the expected return carry.
// Pack the carry bit in bit 32 so C can check both pieces of the guest return.
ikernel_probe_code:
    mov x16, x0
    mov x8, x1
    cmp x2, #1
    svc #0x80
    cset x1, cs
    orr x0, x0, x1, lsl #32
    ret
ikernel_probe_code_end:
.size ikernel_probe_code, . - ikernel_probe_code

.section .note.GNU-stack,"",%progbits
