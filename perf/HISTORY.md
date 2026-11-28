# Dodo — RV32I OoO Core Performance History

Kernel-only IPC (`setStats(1)` → `setStats(0)`) on official UC Berkeley `riscv-tests/benchmarks`.

## IPC Progression

| # | Date | Change / Config | `towers` | `median` | `vvadd` | `qsort` | `multiply` | **Geomean IPC** | **vs Baseline** | **vs Prev** |
|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 2026-11-28 19:08 | baseline (2-wide OoO, 8-ROB, no BP, head-LSU) | 0.435 | 0.590 | 0.668 | 0.668 | 0.772 | **0.616** | baseline | — |

## Kernel Cycle Counts

| # | Change / Config | `towers` | `median` | `vvadd` | `qsort` | `multiply` |
|---:|---|---:|---:|---:|---:|---:|
| 1 | baseline (2-wide OoO, 8-ROB, no BP, head-LSU) | 8,593 | 7,191 | 3,604 | 185,008 | 27,073 |

## Latest Run — 0 / 1 / 2-Commit Cycle Distribution

**baseline (2-wide OoO, 8-ROB, no BP, head-LSU)** (2026-11-28 19:08):

| Benchmark | Kernel Insns | Kernel Cycles | Kernel IPC | 0 / 1 / 2-Commit Cycles |
|---|---:|---:|---:|---|
| `towers` | 3,740 | 8,593 | **0.435** | 65%/27%/8% |
| `median` | 4,241 | 7,191 | **0.590** | 61%/19%/20% |
| `vvadd` | 2,406 | 3,604 | **0.668** | 58%/17%/25% |
| `qsort` | 123,493 | 185,008 | **0.668** | 57%/20%/24% |
| `multiply` | 20,891 | 27,073 | **0.772** | 49%/24%/27% |
