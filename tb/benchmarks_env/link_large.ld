ENTRY(_start)

MEMORY
{
    IMEM (rx)  : ORIGIN = 0x80000000, LENGTH = 128K
    DMEM (rw)  : ORIGIN = 0x80020010, LENGTH = 128K - 0x10
}

PROVIDE(_tohost_addr = 0x80020000);
PROVIDE(_stats_addr  = 0x80020004);
PROVIDE(_stack_top   = 0x8003FFF0);
PROVIDE(_halt_pc     = 0x80020000);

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
