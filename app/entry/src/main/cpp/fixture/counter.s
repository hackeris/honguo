.text
.globl _darwin_fixture
.p2align 2
_darwin_fixture:
    adrp x9, _counter@PAGE
    add x9, x9, _counter@PAGEOFF
    ldr w0, [x9]
    add w0, w0, #1
    str w0, [x9]
    ret

.data
.p2align 2
_counter:
    .long 40
