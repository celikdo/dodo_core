# Dodo — RV32I OoO Core Performance History

Kernel-only IPC (`setStats(1)` → `setStats(0)`) on official UC Berkeley `riscv-tests/benchmarks`.

## IPC Progression

| # | Date | Change / Config | `towers` | `median` | `vvadd` | `qsort` | `multiply` | **Geomean IPC** | **vs Baseline** | **vs Prev** |
|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 2026-11-28 19:08 | baseline (2-wide OoO, 8-ROB, no BP, head-LSU) | 0.435 | 0.590 | 0.668 | 0.668 | 0.772 | **0.616** | baseline | — |
| 2 | 2026-11-28 20:04 | Decoupled IQ_C + Split LQ/SQ + Post-Commit Store Buffer + Byte-Level STLF | 1.039 | 0.864 | 0.891 | 0.889 | 0.780 | **0.889** | +44.4% (1.44x) | +44.4% |
| 3 | 2026-11-28 20:14 | Branch Predictor (Gshare 8b/256 PHT + Pre-decode + 16-RAS + 32-BTB) | 1.208 | 1.070 | 1.430 | 1.068 | 1.263 | **1.200** | +95.0% (1.95x) | +35.1% |

## Kernel Cycle Counts

| # | Change / Config | `towers` | `median` | `vvadd` | `qsort` | `multiply` |
|---:|---|---:|---:|---:|---:|---:|
| 1 | baseline (2-wide OoO, 8-ROB, no BP, head-LSU) | 8,593 | 7,191 | 3,604 | 185,008 | 27,073 |
| 2 | Decoupled IQ_C + Split LQ/SQ + Post-Commit Store Buffer + Byte-Level STLF | 3,600 | 4,907 | 2,699 | 138,856 | 26,772 |
| 3 | Branch Predictor (Gshare 8b/256 PHT + Pre-decode + 16-RAS + 32-BTB) | 3,097 | 3,962 | 1,683 | 115,588 | 16,541 |

## Latest Run — 0 / 1 / 2-Commit Cycle Distribution

**Branch Predictor (Gshare 8b/256 PHT + Pre-decode + 16-RAS + 32-BTB)** (2026-11-28 20:14):

| Benchmark | Kernel Insns | Kernel Cycles | Kernel IPC | 0 / 1 / 2-Commit Cycles |
|---|---:|---:|---:|---|
| `towers` | 3,740 | 3,097 | **1.208** | 19%/41%/40% |
| `median` | 4,241 | 3,962 | **1.070** | 30%/33%/37% |
| `vvadd` | 2,406 | 1,683 | **1.430** | 2%/54%/44% |
| `qsort` | 123,493 | 115,588 | **1.068** | 35%/22%/42% |
| `multiply` | 20,891 | 16,541 | **1.263** | 17%/39%/44% |
