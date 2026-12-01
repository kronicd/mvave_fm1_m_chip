/* m33_harness.c: everything in RAM at the RP2354's SRAM address, as core 1's code is */
ENTRY(_start)
MEMORY { RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 1M }
SECTIONS
{
    .text : { *(.text._start) *(.text*) *(.time_critical*) *(.rodata*) } > RAM
    .data : { *(.data*) } > RAM
    .bss : { *(.bss*) *(COMMON) } > RAM
}
