/* Kernel entry: the loader jumps here in 32-bit protected mode, flat segments. */
.code32
.section .text
.global _start
.extern kmain
.extern __bss_start
.extern __bss_end
.extern __init_array_start
.extern __init_array_end

_start:
    cli
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $0x00800000, %esp /* 8 MiB: above .bss and the 0x400000 back buffer */

    /* clear .bss (the raw loader image does not cover it) */
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
    rep stosb

    /* run C++ static constructors (file-scope objects with initializers) */
    movl $__init_array_start, %ebx
1:
    cmpl $__init_array_end, %ebx
    jae 2f
    movl (%ebx), %eax
    addl $4, %ebx
    testl %eax, %eax
    jz 1b
    call *%eax
    jmp 1b
2:
    andl $-16, %esp
    call kmain

1:  cli
    hlt
    jmp 1b
