ENTRY(_start)
SECTIONS
{
  . = 0x10000;
  .text : { *(.text*) *(.rodata*) }
  . = ALIGN(0x1000);
  .data : { *(.data*) *(.bss*) *(COMMON) }
  /DISCARD/ : { *(.stack*) *(.comment*) *(.note*) *(.reginfo*) }
}
