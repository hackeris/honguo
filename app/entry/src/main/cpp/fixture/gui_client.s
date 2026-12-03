.text
.globl _darwin_fixture
.p2align 2
_darwin_fixture:
    mov w8, #144
    cmp w1, w8
    csel w1, w1, w8, lo
    mov w8, #88
    cmp w2, w8
    csel w2, w2, w8, lo
    ucvtf d0, w1
    ucvtf d1, w2
    mov w8, #96
    ucvtf d2, w8
    mov w8, #40
    ucvtf d3, w8
    adrp x9, _CGContextFillRect@GOTPAGE
    ldr x9, [x9, _CGContextFillRect@GOTPAGEOFF]
    br x9
