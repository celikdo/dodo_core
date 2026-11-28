# Dodo — Dual-Issue Out-of-Order RV32I Core

**Dodo** (`module dodo` in `src/dodo.sv`) is a 2-wide, out-of-order **RV32I** RISC-V processor written in SystemVerilog, verified against official RISC-V compliance suites, QEMU, UC Berkeley C benchmarks, and lockstep Difftest fuzzing.

## Microarchitecture Overview

- **ISA:** Standard RV32I (all 37 base integer instructions)
- **Front-End:** 2-wide fetch (`fetch.sv`) + dual combinational decoders (`decoder.sv`)
- **Rename & Dispatch:** 2-wide register renaming (`rename_table.sv`, `rename_dispatch.sv`) with intra-pair RAW forwarding and architectural register file (`regfile_arf.sv`)
- **Reorder Buffer (ROB):** 8-entry ROB-as-PRF (`rob.sv`) with 2-wide in-order commit, commit-time branch/jump recovery, and same-cycle CDB bypass
- **Issue Queues & Execution Units:**
  - `IQ_A` (4-entry) → `alu_branch_unit.sv` (ALU + branch/jump resolution)
  - `IQ_B` (4-entry) → `alu_unit.sv` (ALU, overflows to `IQ_A` when full)
  - `IQ_C` (4-entry) → `lsu.sv` (ROB-head-gated load/store unit supporting `LB/LH/LW/LBU/LHU/SB/SH/SW`)
- **Parameterized Memories:** `IMEM_WORDS` and `DMEM_WORDS` (default `2048` = 8 KB each; scalable for large benchmarks/compliance binaries)

## Repository Layout

```text
dodo_core/
├── src/                  # SystemVerilog RTL (top module: src/dodo.sv)
│   └── pkg/riscv_pkg.sv  # RISC-V types, enums, and OoO struct definitions
├── tb/                   # Verilator + C++ testbenches, Difftest, benchmark & compliance envs
├── perf/                 # Automated kernel-only IPC history (history.csv & HISTORY.md)
└── Makefile              # Lint, verification suites, benchmarks, waveforms, and perf tracking
```

## Verification Status

| Suite | Checker / Reference | Status |
|---|---|---|
| **Verilator `-Wall` Lint** | `verilator --lint-only` | **0 warnings** |
| **Official `riscv-tests` (`rv32ui`)** | Upstream self-checking (`tohost == 1`) | **40 / 40 PASS** |
| **Official `riscv-arch-test` (`rv32i/I`)** | Byte-for-byte signature match vs **`qemu-riscv32`** | **38 / 38 PASS** |
| **Official `riscv-tests/benchmarks`** | Upstream `verify()` (`towers`, `multiply`, `vvadd`, `median`, `qsort`) | **5 / 5 PASS** |
| **Lockstep Difftest & Random Fuzzer** | In-order RV32I reference model + full DMEM check | **14 directed + 1,000+ random PASS** |

## Performance Tracking

Kernel-only IPC progression (`setStats(1)` → `setStats(0)`) is tracked automatically in **[perf/HISTORY.md](perf/HISTORY.md)** and **[perf/history.csv](perf/history.csv)**.

## Quick Start (Ubuntu / WSL)

### 1. Install dependencies
```bash
sudo apt update
sudo apt install -y verilator g++ make python3 git gcc-riscv64-unknown-elf qemu-user
```

### 2. Fetch upstream RISC-V test suites
```bash
make setup-tests
```

### 3. Run verification & benchmarks
```bash
make lint          # Verilator -Wall lint on module dodo
make official      # Run all 3 independent upstream suites (riscv-tests + arch-tests + benchmarks)
make riscv-tests   # 40 official rv32ui tests (8KB core)
make arch-tests    # 38 official riscv-arch-test rv32i/I tests vs qemu-riscv32
make benchmarks    # 5 official UC Berkeley C benchmarks with kernel-only IPC stats
make test          # Directed + 200 random Difftest programs + sample C test
make fuzz N=1000   # Heavy constrained-random Difftest fuzzing
make perf LABEL="describe your change"   # Record a new benchmark entry to perf/HISTORY.md
make waves TEST=ooo_branch_flush_slot0   # Dump VCD waveform to build/
```
