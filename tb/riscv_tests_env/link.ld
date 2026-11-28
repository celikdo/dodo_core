ENTRY(_start)

MEMORY
{
    IMEM (rx)  : ORIGIN = 0x80000000, LENGTH = 8K
    DMEM (rw)  : ORIGIN = 0x80002010, LENGTH = 8K - 0x10
}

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
        *(.bss*)
        *(.sbss*)
        *(COMMON)
    } > DMEM
}
