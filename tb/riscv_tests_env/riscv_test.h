// Pure RV32I environment header for running official upstream riscv-tests
// (isa/rv32ui/*.S) on cores without CSR/trap hardware.
// Writes pass (1) or fail ((TESTNUM << 1) | 1) to DMEM[0] (tohost) and halts
// by jumping to 0x80002000 (end of IMEM).

#ifndef _ENV_RV32I_TEST_H
#define _ENV_RV32I_TEST_H

#define TESTNUM gp

#define RVTEST_RV32U
#define RVTEST_RV32M
#define RVTEST_RV64U

#define RVTEST_CODE_BEGIN                                               \
        .section .text.init;                                            \
        .align  2;                                                      \
        .globl  _start;                                                 \
_start:

#define RVTEST_PASS                                                     \
        li      TESTNUM, 1;                                             \
        sw      TESTNUM, 0(zero);                                       \
        lui     t0, 0x80002;                                            \
        jr      t0;

#define RVTEST_FAIL                                                     \
        slli    TESTNUM, TESTNUM, 1;                                    \
        ori     TESTNUM, TESTNUM, 1;                                    \
        sw      TESTNUM, 0(zero);                                       \
        lui     t0, 0x80002;                                            \
        jr      t0;

#define RVTEST_CODE_END

#define RVTEST_DATA_BEGIN                                               \
        .align  4;                                                      \
        .global begin_signature;                                        \
begin_signature:

#define RVTEST_DATA_END                                                 \
        .align  4;                                                      \
        .global end_signature;                                          \
end_signature:

#endif
