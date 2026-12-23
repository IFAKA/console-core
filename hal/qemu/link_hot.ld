/* link.ld with the hot code (.time_critical.*, LK_HOT_SRAM) in RAM, as the Pico build has it in SRAM: the profiler's
   heat camera (./prof.sh --flame) then sees those functions as SRAM (cost 1, no flash cache) and the rest as flash.
   QEMU loads RAM sections in place, so there is no copy at start. The linker adds the far-call veneers by itself. */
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
    .hot     : { *(.time_critical*) } > RAM
    .data    : { *(.data*) } > RAM
    .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > RAM
    _estack = ORIGIN(RAM) + LENGTH(RAM);
}
