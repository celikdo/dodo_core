    .section .text.start, "ax"
    .globl _start
_start:
    # Initialize stack pointer near top of 8KB DMEM (0x1FF0)
    li   sp, 0x1FF0
    call main
    # Store return value to DMEM[0] (address 0x0000) for easy inspection
    sw   a0, 0(zero)
    # Halt cleanly by jumping to end of IMEM (0x80002000) where fetch stops
    lui  t0, 0x80002
    jr   t0
