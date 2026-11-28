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
  . = ALIGN(16);
  __bss_start = .;
  .bss    : { *(COMMON) *(.bss*) }
  . = ALIGN(16);
  __bss_end = .;
  _kernel_end = .;
  /DISCARD/ : { *(.comment*) *(.note*) *(.eh_frame*) *(.debug*) }
}
