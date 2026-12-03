.text
.globl _darwin_fixture
.p2align 2
_darwin_fixture:
    cmp w0, #2
    b.ne 2f
    stp x19, x30, [sp, #-16]!
    ldr x1, [x1, #8]
    mov x2, #0
1:
    ldrb w3, [x1, x2]
    cbz w3, 3f
    add x2, x2, #1
    b 1b
2:
    mov w0, #64
    ret
3:
    mov x19, x2
    mov w0, #1
    adrp x9, _write@GOTPAGE
    ldr x9, [x9, _write@GOTPAGEOFF]
    blr x9
    cmp x0, x19
    cset w0, ne
    ldp x19, x30, [sp], #16
    ret
