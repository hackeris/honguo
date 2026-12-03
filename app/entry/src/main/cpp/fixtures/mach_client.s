.text
.globl _darwin_fixture
.p2align 2
_darwin_fixture:
    mov w4, w1
    mov w1, #3
    mov w2, #32
    mov w3, #32
    mov w5, #0
    mov w6, #0
    adrp x9, _mach_msg@GOTPAGE
    ldr x9, [x9, _mach_msg@GOTPAGEOFF]
    br x9
