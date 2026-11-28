/* VBE BIOS calls from protected mode.
 *
 * A small real-mode stub is copied to physical 0x5000 at run time, so all of
 * its 16-bit offsets are tiny and its selectors are trivial:
 *
 *   selector 0x08 = 16-bit code, base 0x5000, limit 64 KiB  (the stub)
 *   selector 0x10 = 16-bit data, base 0x0000, limit 64 KiB
 *
 * Communication with the kernel happens through fixed low-memory addresses,
 * so the stub needs no link-time relocations of its own:
 *
 *   0x4600 eax, 0x4604 ebx, 0x4608 ecx, 0x460C edx, 0x4610 esi, 0x4614 edi
 *   0x4618 es (word), 0x461A ds (word)
 *   0x461C..0x4626 results eax ebx ecx edx esi edi (words); 0x4628 es, 0x462A ds
 *   0x4650 saved GDTR (6), 0x4658 saved IDTR (6), 0x4660 saved ESP (4)
 *   0x4664 saved IMR1, 0x4665 saved IMR2
 *   0x4670 temporary GDT (4 descriptors) and its GDTR at 0x4690
 */

.code32
.section .text

.global vbe_bios_int10
vbe_bios_int10:
    pushal
    cli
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

    /* temporary GDT:
     *   0x00 null
     *   0x08 code16, base 0x00005000, limit 0xFFFF
     *   0x10 data16, base 0x00000000, limit 0xFFFF
     *   0x18 unused */
    movl $0x00000000, 0x4670
    movl $0x00000000, 0x4674
    movl $0x5000FFFF, 0x4678
    movl $0x000F9A00, 0x467C       /* base 23:16 = 0x05 -> base 0x5000 */
    movl $0x0000FFFF, 0x4680
    movl $0x000F9200, 0x4684
    movl $0x00000000, 0x4688
    movl $0x00000000, 0x468C
    movw $0x001F, 0x4690
    movl $0x00004670, 0x4692

    /* copy the stub to 0x5000 */
    cld
    movl $vbe_stub_start, %esi
    movl $0x00005000, %edi
    movl $vbe_stub_end - vbe_stub_start, %ecx
    rep movsb

    lgdt 0x4690
    .byte 0xEA                  /* far jump, 32-bit offset */
    .long 0x00000000
    .word 0x0008

/* ---- 16-bit stub, runs at 0x5000:0000 after the copy ---- */
.code16
.global vbe_stub_start
vbe_stub_start:
    movw $0x0010, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    movw $0x7C00, %sp

    movw %ss:0x4600, %ax
    movw %ss:0x4604, %bx
    movw %ss:0x4608, %cx
    movw %ss:0x460C, %dx
    movw %ss:0x4610, %si
    movw %ss:0x4614, %di
    movw %ss:0x4618, %bp          /* ES value */

    /* leave protected mode; CS is base 0x5000 / limit 64 KiB / D=0 */
    movl %cr0, %eax
    andl $0xFFFFFFFE, %eax
    movl %eax, %cr0

    mov %bp, %es
    movw %ss:0x461A, %bx
    mov %bx, %ds
    int $0x10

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
    .byte 0x66, 0xEA            /* 32-bit far jump back into the kernel */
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

    popal
    ret
