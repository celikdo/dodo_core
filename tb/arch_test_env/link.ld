ENTRY(_start)

MEMORY
{
    IMEM (rx)  : ORIGIN = 0x80000000, LENGTH = 128K
    DMEM (rw)  : ORIGIN = 0x80020000, LENGTH = 128K
}

SECTIONS
{
    .text.init : {
        *(.text.init)
    } > IMEM

    .text : {
        *(.text*)
    } > IMEM

    .sig : {
        *(.sig)
    } > DMEM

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
