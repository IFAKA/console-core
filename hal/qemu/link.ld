/* QEMU mps2-an505 (Cortex-M33), secure aliases: code in SSRAM1, data in SSRAM2. */
MEMORY
{
    CODE (rx)  : ORIGIN = 0x10000000, LENGTH = 4M
    RAM  (rwx) : ORIGIN = 0x38000000, LENGTH = 2M
}

ENTRY(reset)

SECTIONS
{
    .vectors : { KEEP(*(.vectors)) } > CODE
    .text    : { *(.text*) *(.rodata*) } > CODE
    .data    : { *(.data*) } > RAM          /* QEMU loads it in place: no copy needed */
    .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > RAM
    _estack = ORIGIN(RAM) + LENGTH(RAM);
}
