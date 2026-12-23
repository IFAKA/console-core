/* The Pico 2's own map, for arcsim-gem5's RP2350 model: code and constants in flash behind the
   XIP cache (0x10000000), data and stack in the 520 KB of SRAM (0x20000000). The vectors come
   first: gem5 resets from the image's lowest address. */
MEMORY
{
    CODE (rx)  : ORIGIN = 0x10000000, LENGTH = 4M
    RAM  (rwx) : ORIGIN = 0x20000000, LENGTH = 0x82000
}

ENTRY(reset)

SECTIONS
{
    .vectors : { KEEP(*(.vectors)) } > CODE
    .text    : { *(.text*) *(.rodata*) } > CODE
    .data    : { *(.data*) } > RAM
    .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > RAM
    _estack = ORIGIN(RAM) + LENGTH(RAM);
}
