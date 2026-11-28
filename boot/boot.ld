/* 512-byte boot sector linked as a flat binary based at 0x7c00 */
ENTRY(_start)
SECTIONS
{
  . = 0x7c00;
  .text : { *(.text) *(.rodata*) *(.data*) *(COMMON) }
  . = 0x7c00 + 446;
  .part : { *(.part) }
  /DISCARD/ : { *(.bss) *(.comment*) *(.note*) *(.eh_frame*) }
}
ASSERT(SIZEOF(.text) <= 446, "boot code must leave room for the partition table")
