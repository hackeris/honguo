// Three 16 KiB, self-contained test files. No Apple system files are embedded.
// The MH_DYLINKER stub enters this fixture's LC_MAIN only. It cannot load libraries.
.section .rodata.ikernel_guest,"a",%progbits
.balign 8

.macro text_segment address
    .long 0x19, 72                 // LC_SEGMENT_64
    .ascii "__TEXT"
    .zero 10
    .quad \address, 16384, 0, 16384
    .long 5, 5, 0, 0              // r-x
.endm

.global honguo_guest_executable
.hidden honguo_guest_executable
honguo_guest_executable:
    .long 0xfeedfacf, 0x0100000c, 0, 2, 3, 120, 0x200001, 0
    text_segment 0x100000000
    .long 0x32, 24, 1, 0xb0000, 0xb0000, 0  // LC_BUILD_VERSION, macOS
    .long 0x80000028, 24                   // LC_MAIN
    .quad .Lentry-honguo_guest_executable, 0
.Lentry:
    cmp x0, #2
    b.ne .Lfail
    ldr x19, [x1, #8]              // argv[1]
    cbz x19, .Lfail
    mov x16, #20                   // getpid()
    svc #0x80
    b.cs .Lfail
    cmp x0, #100                   // ikernel's first non-launchd guest PID
    b.ne .Lfail
    mov x0, #-1
    mov x16, #6                    // close(-1) -> carry set, EBADF
    svc #0x80
    b.cc .Lfail
    cmp x0, #9
    b.ne .Lfail
    mov x20, #0
.Llength:
    ldrb w2, [x19, x20]
    cbz w2, .Lwrite
    add x20, x20, #1
    cmp x20, #64
    b.lo .Llength
    b .Lfail
.Lwrite:
    mov x0, #1
    mov x1, x19
    mov x2, x20
    mov x16, #4                    // write(1, argv[1], strlen(argv[1]))
    svc #0x80
    b.cs .Lfail
    cmp x0, x20
    b.ne .Lfail
    mov x0, #42
    b .Lexit
.Lfail:
    mov x0, #1
.Lexit:
    mov x16, #1
    svc #0x80
    brk #0
    .zero 16384-(.-honguo_guest_executable)

.global honguo_guest_bootstrap
.hidden honguo_guest_bootstrap
honguo_guest_bootstrap:
    .long 0xfeedfacf, 0x0100000c, 0, 7, 2, 360, 1, 0
    text_segment 0
    .long 5, 288, 6, 68           // LC_UNIXTHREAD, ARM_THREAD_STATE64
    .zero 256
    .quad .Lstart-honguo_guest_bootstrap, 0
.Lstart:
    ldp x9, x0, [sp]               // main image, argc
    add x1, sp, #16                // argv
    ldr x10, [x9, #136]            // entryoff from our LC_MAIN
    add x10, x9, x10
    br x10
    .zero 16384-(.-honguo_guest_bootstrap)

.global honguo_guest_empty_cache
.hidden honguo_guest_empty_cache
honguo_guest_empty_cache:
    .asciz "dyld_v1  arm64e"
    .long 512, 1
    .zero 0xe8-(.-honguo_guest_empty_cache)
    .quad 16384
    .zero 512-(.-honguo_guest_empty_cache)
    .quad 0x180000000, 16384, 0
    .long 1, 1                     // one read-only mapping, no images
    .zero 16384-(.-honguo_guest_empty_cache)
.section .note.GNU-stack,"",%progbits
