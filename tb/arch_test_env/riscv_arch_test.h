// Pure-RV32I environment header for official RISC-V International riscv-arch-test
// (tests/rv32i/I/I-*.S).
// Supports two identical-address builds:
//   -DRTL_MODEL  : writes signature size to DMEM[1], tohost=1 to DMEM[0], halts at 0x80010000
//   -DQEMU_MODEL : writes raw signature bytes to stdout via Linux write() + exit(0)

#ifndef _RISCV_ARCH_TEST_H
#define _RISCV_ARCH_TEST_H

#define XLEN 32
#define REGWIDTH 4
#define SIG_STRIDE 4

#define LREG lw
#define SREG sw
#define LA(reg, sym) la reg, sym
#define LI(reg, imm) li reg, imm

#define RVTEST_TESTDATA_LOAD_INT(ptr, rd) \
    lw rd, 0(ptr); \
    addi ptr, ptr, 4

#define RVTEST_SIGUPD(sigptr, linkptr, tmpreg, valreg, label, strlabel) \
    sw valreg, 0(sigptr); \
    addi sigptr, sigptr, 4

.macro RVTEST_BEGIN
    .text
    .align 2
    .option push
    .option norvc
    .globl _start
_start:
    la x2, rvtest_sig_begin
    la x3, rvtest_data_begin
.endm

.macro RVMODEL_HALT
#ifdef QEMU_MODEL
    // Linux RV32 write(fd=1, buf=rvtest_sig_begin, count=SIGUPD_COUNT*4)
    li a0, 1
    la a1, rvtest_sig_begin
    li a2, (SIGUPD_COUNT * 4)
    li a7, 64
    ecall
    // Linux RV32 exit(0)
    li a0, 0
    li a7, 93
    ecall
#else
    // RTL model: store signature byte count in DMEM[1], tohost=1 in DMEM[0], halt at PcHi
    la t1, rvtest_tohost
    li t0, (SIGUPD_COUNT * 4)
    sw t0, 4(t1)
    li t0, 1
    sw t0, 0(t1)
    lui t0, 0x80020
    jr t0
#endif
.endm

.macro RVTEST_CODE_END
    .option pop
    RVMODEL_HALT
.endm

.macro RVTEST_DATA_BEGIN
    .section .data, "aw"
    .p2align 8
scratch:
    .dword 0xDEAD0001FFFEBEEF, 0xDEAD0002FFFDBEEF
    .dword 0xDEAD0003FFFCBEEF, 0xDEAD0004FFFBBEEF
    .dword 0xDEAD0005FFFABEEF, 0xDEAD0006FFF9BEEF
    .dword 0xDEAD0007FFF8BEEF, 0xDEAD0008FFF7BEEF
    .dword 0xDEAD0009FFF6BEEF, 0xDEAD000AFFF5BEEF
    .dword 0xDEAD000BFFF4BEEF, 0xDEAD000CFFF3BEEF
    .dword 0xDEAD000DFFF2BEEF, 0xDEAD000EFFF1BEEF
    .dword 0xDEAD000FFFF0BEEF, 0xDEAD0010FFEFBEEF
    .dword 0xDEAD0011FFEEBEEF, 0xDEAD0012FFEDBEEF
    .dword 0xDEAD0013FFECBEEF, 0xDEAD0014FFEBBEEF
    .dword 0xDEAD0015FFEABEEF, 0xDEAD0016FFE9BEEF
    .dword 0xDEAD0017FFE8BEEF, 0xDEAD0018FFE7BEEF
    .dword 0xDEAD0019FFE6BEEF, 0xDEAD001AFFE5BEEF
    .dword 0xDEAD001BFFE4BEEF, 0xDEAD001CFFE3BEEF
    .dword 0xDEAD001DFFE2BEEF, 0xDEAD001EFFE1BEEF
    .dword 0xDEAD001FFFE0BEEF, 0xDEAD0020FFDFBEEF
    .dword 0xDEAD0021FFDEBEEF
    .p2align 4
    .globl rvtest_data_begin
rvtest_data_begin:
.endm

.macro RVTEST_DATA_END
.endm

.macro RVTEST_SIG_SETUP
    .section .sig, "aw"
    .align 4
    .globl rvtest_tohost
rvtest_tohost:
    .word 0
    .word 0
    .word 0
    .word 0
    .globl rvtest_sig_begin
rvtest_sig_begin:
    .fill SIGUPD_COUNT, 4, 0xdeadbeef
    .globl rvtest_sig_end
rvtest_sig_end:
.endm

#endif
