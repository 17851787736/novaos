/* BIOS calls from protected mode (VBE int 10h and int 15h).
 *
 * A small real-mode stub is copied to physical 0x5000 at run time.  The trick
 * is the jump back into real mode: after clearing CR0.PE the code is still
 * addressed through the old protected-mode CS cache, so a 16-bit far jump
 * (0x66 0xEA) to 0x0000:0x5000 has to reload CS with a real-mode segment.
 *
 * Communication with the kernel happens through fixed low-memory addresses:
 *
 *   0x4600 eax, 0x4604 ebx, 0x4608 ecx, 0x460C edx, 0x4610 esi, 0x4614 edi
 *   0x4618 es (word), 0x461A ds (word), 0x4630 interrupt vector (0x10 default)
 *   0x461C..0x4626 results eax ebx ecx edx esi edi (words); 0x4628 es, 0x462A ds
 *   0x4650 saved GDTR (6), 0x4658 saved IDTR (6), 0x4660 saved ESP (4)
 *   0x4664 saved IMR1, 0x4665 saved IMR2
 */

.code32
.section .text

.global vbe_bios_int10
vbe_bios_int10:
    pushal
    pushfl
    cli                          /* flags are restored on the way out: without
                                  * that the shell keeps running with IF = 0 and
                                  * the keyboard IRQ never arrives again */
    movl %esp, 0x4660
    sgdt 0x4650
    sidt 0x4658

    /* mask both PICs */
    inb $0x21, %al
    movb %al, 0x4664
    inb $0xA1, %al
    movb %al, 0x4665
    movb $0xFF, %al
    outb %al, $0x21
    outb %al, $0xA1

    /* copy the stub to 0x5000 */
    cld
    movl $vbe_stub_start, %esi
    movl $0x00005000, %edi
    movl $vbe_stub_end - vbe_stub_start, %ecx
    rep movsb

    /* leave protected mode, then far jump to 0x0000:0x5000 (16-bit far jump) */
    movl %cr0, %eax
    andl $0xFFFFFFFE, %eax
    movl %eax, %cr0
    .byte 0x66, 0xEA
    .word 0x5000
    .word 0x0000

/* ---- 16-bit stub, runs at 0x0000:0x5000 ---- */
.code16
.global vbe_stub_start
vbe_stub_start:
    movw $0x0000, %ax
    mov %ax, %ds
    mov %ax, %ss
    movw $0x7C00, %sp

    movw %ss:0x4618, %ax          /* ES value */
    mov %ax, %es
    movw %ss:0x461A, %ax          /* DS value */
    mov %ax, %ds

    movw %ss:0x4600, %ax
    movw %ss:0x4604, %bx
    movw %ss:0x4608, %cx
    movw %ss:0x460C, %dx
    movw %ss:0x4610, %si
    movw %ss:0x4614, %di

    cmpb $0x15, %ss:0x4630
    je .Lvec15
    int $0x10
    jmp .Lvecdone
.Lvec15:
    int $0x15
.Lvecdone:
    movw %ax, %ss:0x461C
    movw %bx, %ss:0x461E
    movw %cx, %ss:0x4620
    movw %dx, %ss:0x4622
    movw %si, %ss:0x4624
    movw %di, %ss:0x4626
    movw %es, %ss:0x4628
    movw %ds, %ss:0x462A

    /* back to protected mode with the kernel GDT */
    movw $0x0000, %ax
    mov %ax, %ds
    lgdt 0x4650
    lidt 0x4658
    movl %cr0, %eax
    orl $1, %eax
    movl %eax, %cr0
    .byte 0xEA                  /* 32-bit far jump back into the kernel */
    .long vbe_pm_back
    .word 0x0008
.global vbe_stub_end
vbe_stub_end:

.code32
vbe_pm_back:
    movw $0x0010, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    movl 0x4660, %esp

    movb 0x4664, %al
    outb %al, $0x21
    movb 0x4665, %al
    outb %al, $0xA1

    popfl
    popal
    ret
