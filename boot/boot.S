/* NovaOS boot sector: 512-byte MBR.
 * Loads the kernel (starting at LBA 1) into 0x10000 via BIOS EDD, then enters
 * 32-bit protected mode and calls the kernel entry point.
 * Assemble with: gcc -m32 -DKERNEL_SECTORS=200 -c boot.S
 */
#ifndef KERNEL_SECTORS
#define KERNEL_SECTORS 200
#endif
#define LOAD_SEG 0x1000          /* kernel physical address 0x10000 */

.code16
.section .text
.global _start
_start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7c00, %sp
    movb %dl, drive

    movw $msg_boot, %si
    call puts

    inb $0x92, %al            /* enable A20 through the fast gate */
    orb $0x02, %al
    andb $0xFE, %al
    outb %al, $0x92

    movb $0x41, %ah           /* EDD present? */
    movw $0x55AA, %bx
    movb drive, %dl
    int $0x13
    jc disk_err
    cmpw $0xAA55, %bx
    jne disk_err

    movl $1, lba
    movw $LOAD_SEG, %ax
    movw %ax, seg
    movw $KERNEL_SECTORS, %cx
1:
    pushw %cx
    movw seg, %ax
    movw %ax, dap_seg
    movl lba, %eax
    movl %eax, dap_lba
    movl $0, dap_lba+4
    movb drive, %dl
    movw $dap, %si
    movb $0x42, %ah
    int $0x13
    jc disk_err
    addw $0x20, seg
    addl $1, lba
    popw %cx
    loop 1b

    movw $msg_ok, %si
    call puts

    lgdt gdt_desc
    movl %cr0, %eax
    orl $0x00000001, %eax
    movl %eax, %cr0
    ljmp $0x08, $pm_start

disk_err:
    movw $msg_err, %si
    call puts
1:  hlt
    jmp 1b

puts:                         /* print DS:SI, zero terminated, BIOS teletype */
    lodsb
    testb %al, %al
    jz 2f
    movb $0x0E, %ah
    movw $0x0007, %bx
    int $0x10
    jmp puts
2:  ret

.code32
pm_start:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $0x90000, %esp
    movl $0x10000, %eax
    call *%eax
1:  cli
    hlt
    jmp 1b

.section .rodata
msg_boot: .asciz "NovaOS loader 0.1\r\n"
msg_ok:   .asciz "Loading kernel at 0x10000...\r\n"
msg_err:  .asciz "Disk read error or no EDD support - system halted.\r\n"

.section .data
drive:   .byte 0
lba:     .long 0
seg:     .word 0

.align 4
dap:
    .byte 0x10, 0x00
    .word 1                  /* one sector per call */
dap_off: .word 0
dap_seg: .word LOAD_SEG
dap_lba: .long 0
         .long 0

.align 8
gdt:
    .quad 0
    .quad 0x00CF9A000000FFFF /* 0x08: flat 32-bit code */
    .quad 0x00CF92000000FFFF /* 0x10: flat data */
gdt_end:
gdt_desc:
    .word gdt_end - gdt - 1
    .long gdt

/* offset 446..509: MBR partition table (patched by the build script),
   then the 0x55AA signature at offset 510. */
.section .part,"a"
.fill 64, 1, 0
.word 0xAA55
