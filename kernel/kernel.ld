/* Flat 32-bit kernel linked for physical 0x10000, loaded raw by the boot sector. */
ENTRY(_start)
SECTIONS
{
  . = 0x10000;
  .text   : { *(.text*) }
  .rodata : { *(.rodata*) }
  .data   : { *(.data*) }
  .init_array : ALIGN(4) {
    __init_array_start = .;
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array))
    __init_array_end = .;
  }
  /* .bss is NOBITS: nothing to load, so park it above the low 640 KiB memory
   * map.  The old placement ran past 0xA0000 and into the VGA window / B SS,
   * which is exactly where the text console and the BIOS keep their buffers. */
  . = 0x200000;
  . = ALIGN(16);
  __bss_start = .;
  .bss    : { *(COMMON) *(.bss*) }
  . = ALIGN(16);
  __bss_end = .;
  _kernel_end = .;
  /DISCARD/ : { *(.comment*) *(.note*) *(.eh_frame*) *(.debug*) }
}
