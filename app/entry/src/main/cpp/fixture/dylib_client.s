.text
.globl _darwin_fixture
.p2align 2
_darwin_fixture:
    adrp x9, _fixture_add@GOTPAGE
    ldr x9, [x9, _fixture_add@GOTPAGEOFF]
    br x9
