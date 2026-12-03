.text
.globl _CGContextFillRect
.p2align 2
_CGContextFillRect:
    adrp x9, draw_handler@PAGE
    ldr x9, [x9, draw_handler@PAGEOFF]
    br x9

.data
.p2align 3
draw_handler:
    .quad 0
