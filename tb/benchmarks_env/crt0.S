    .section .text.init, "ax"
    .globl _start
_start:
    # Initialize stack pointer near top of DMEM
    la   sp, _stack_top
    # Zero .bss
    la   t0, __bss_start
    la   t1, __bss_end
1:
    bgeu t0, t1, 2f
    sw   zero, 0(t0)
    addi t0, t0, 4
    j    1b
2:
    li   a0, 0
    li   a1, 0
    call main
    # Convention: main() returns 0 on PASS -> tohost = 1; nonzero -> (a0 << 1) | 1
    la   t1, _tohost_addr
    beqz a0, 3f
    slli a0, a0, 1
    ori  a0, a0, 1
    j    4f
3:
    li   a0, 1
4:
    sw   a0, 0(t1)
    # Halt cleanly at end of IMEM
    la   t0, _halt_pc
    jr   t0
