ENTRY(_start)

MEMORY
{
    IMEM (rx)  : ORIGIN = 0x80000000, LENGTH = 8K
    DMEM (rw)  : ORIGIN = 0x80002010, LENGTH = 8K - 0x10
}

PROVIDE(_tohost_addr = 0x80002000);
PROVIDE(_stats_addr  = 0x80002004);
PROVIDE(_stack_top   = 0x80003FF0);
PROVIDE(_halt_pc     = 0x80002000);

SECTIONS
{
    .text.init : {
        *(.text.init)
    } > IMEM

    .text : {
        *(.text*)
    } > IMEM

    .rodata : {
        *(.rodata*)
    } > DMEM

    .data : {
        *(.data*)
        *(.sdata*)
    } > DMEM

    .bss : {
        __bss_start = .;
        *(.bss*)
        *(.sbss*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > DMEM
}
