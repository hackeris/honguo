    .text
    .p2align 2
    .global cocoa_darwin_snprintf
    .type cocoa_darwin_snprintf, %function
cocoa_darwin_snprintf:
    // Darwin arm64 passes the first unnamed argument on the stack.
    ldr x3, [sp]
    b cocoa_format_string
    .size cocoa_darwin_snprintf, .-cocoa_darwin_snprintf
    .section .note.GNU-stack,"",%progbits
