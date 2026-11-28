#!/usr/bin/env python3
"""Run `make benchmarks`, append kernel-only metrics to perf/history.csv,
and regenerate perf/HISTORY.md with speedup deltas vs baseline & previous run."""

import argparse
import csv
import datetime
import math
import os
import re
import subprocess
import sys

BENCHMARKS = ["towers", "median", "vvadd", "qsort", "multiply"]

LINE_RE = re.compile(
    r"^\[PASS\]\s+bench-(\w+)\s+\[\w+\].*?"
    r"kernel=\((\d+)\s+insns,\s+(\d+)\s+cyc,\s+IPC=([0-9.]+),\s+"
    r"0/1/2-ret=(\d+%/\d+%/\d+%)\)"
)


def git_rev(root: str) -> str:
    try:
        out = subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"], cwd=root, stderr=subprocess.DEVNULL
        ).decode().strip()
        dirty = subprocess.call(
            ["git", "diff", "--quiet"], cwd=root, stderr=subprocess.DEVNULL
        ) != 0
        return out + ("*" if dirty else "")
    except Exception:
        return "nogit"


def geomean(vals: list[float]) -> float:
    return math.exp(sum(math.log(v) for v in vals) / len(vals))


def write_markdown(md_path: str, rows: list[dict]) -> None:
    lines = [
        "# Dodo — RV32I OoO Core Performance History",
        "",
        "Kernel-only IPC (`setStats(1)` → `setStats(0)`) on official UC Berkeley `riscv-tests/benchmarks`.",
        "",
        "## IPC Progression",
        "",
        "| # | Date | Change / Config | `towers` | `median` | `vvadd` | `qsort` | `multiply` | **Geomean IPC** | **vs Baseline** | **vs Prev** |",
        "|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|",
    ]
    base_gm = float(rows[0]["geomean_ipc"]) if rows else 1.0
    prev_gm = base_gm

    for idx, r in enumerate(rows, 1):
        gm = float(r["geomean_ipc"])
        vs_base = "baseline" if idx == 1 else f"{((gm / base_gm) - 1.0) * 100:+.1f}% ({gm / base_gm:.2f}x)"
        vs_prev = "—" if idx == 1 else f"{((gm / prev_gm) - 1.0) * 100:+.1f}%"
        lines.append(
            f"| {idx} | {r['timestamp']} | {r['label']} | "
            f"{float(r['towers_ipc']):.3f} | {float(r['median_ipc']):.3f} | "
            f"{float(r['vvadd_ipc']):.3f} | {float(r['qsort_ipc']):.3f} | "
            f"{float(r['multiply_ipc']):.3f} | **{gm:.3f}** | {vs_base} | {vs_prev} |"
        )
        prev_gm = gm

    lines += [
        "",
        "## Kernel Cycle Counts",
        "",
        "| # | Change / Config | `towers` | `median` | `vvadd` | `qsort` | `multiply` |",
        "|---:|---|---:|---:|---:|---:|---:|",
    ]
    for idx, r in enumerate(rows, 1):
        lines.append(
            f"| {idx} | {r['label']} | "
            f"{int(r['towers_cyc']):,} | {int(r['median_cyc']):,} | "
            f"{int(r['vvadd_cyc']):,} | {int(r['qsort_cyc']):,} | "
            f"{int(r['multiply_cyc']):,} |"
        )

    lines += [
        "",
        "## Latest Run — 0 / 1 / 2-Commit Cycle Distribution",
        "",
    ]
    if rows:
        last = rows[-1]
        lines += [
            f"**{last['label']}** ({last['timestamp']}):",
            "",
            "| Benchmark | Kernel Insns | Kernel Cycles | Kernel IPC | 0 / 1 / 2-Commit Cycles |",
            "|---|---:|---:|---:|---|",
        ]
        for b in BENCHMARKS:
            lines.append(
                f"| `{b}` | {int(last[f'{b}_insns']):,} | {int(last[f'{b}_cyc']):,} | "
                f"**{float(last[f'{b}_ipc']):.3f}** | {last[f'{b}_ret']} |"
            )

    with open(md_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--label", required=True, help="Short description of this core configuration")
    args = ap.parse_args()

    root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    perf_dir = os.path.join(root, "perf")
    os.makedirs(perf_dir, exist_ok=True)
    csv_path = os.path.join(perf_dir, "history.csv")
    md_path = os.path.join(perf_dir, "HISTORY.md")

    proc = subprocess.run(
        ["make", "benchmarks"], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
    )
    print(proc.stdout, end="")
    if proc.returncode != 0:
        print("Error: `make benchmarks` failed; not recording perf entry.", file=sys.stderr)
        return proc.returncode

    metrics: dict[str, dict[str, str]] = {}
    for line in proc.stdout.splitlines():
        m = LINE_RE.match(line.strip())
        if m:
            name, insns, cyc, ipc, ret = m.groups()
            metrics[name] = {"insns": insns, "cyc": cyc, "ipc": ipc, "ret": ret}

    missing = [b for b in BENCHMARKS if b not in metrics]
    if missing:
        print(f"Error: missing benchmark metrics: {missing}", file=sys.stderr)
        return 1

    gm = geomean([float(metrics[b]["ipc"]) for b in BENCHMARKS])
    fieldnames = ["timestamp", "git_rev", "label", "geomean_ipc"]
    for b in BENCHMARKS:
        fieldnames += [f"{b}_ipc", f"{b}_cyc", f"{b}_insns", f"{b}_ret"]

    new_row = {
        "timestamp": datetime.datetime.now().strftime("%Y-%m-%d %H:%M"),
        "git_rev": git_rev(root),
        "label": args.label,
        "geomean_ipc": f"{gm:.4f}",
    }
    for b in BENCHMARKS:
        new_row[f"{b}_ipc"] = metrics[b]["ipc"]
        new_row[f"{b}_cyc"] = metrics[b]["cyc"]
        new_row[f"{b}_insns"] = metrics[b]["insns"]
        new_row[f"{b}_ret"] = metrics[b]["ret"]

    rows: list[dict] = []
    if os.path.exists(csv_path):
        with open(csv_path, newline="", encoding="utf-8") as f:
            rows = list(csv.DictReader(f))
    rows.append(new_row)

    with open(csv_path, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(rows)

    write_markdown(md_path, rows)

    print(f"\nRecorded run #{len(rows)} '{args.label}' -> geomean IPC = {gm:.3f}")
    if len(rows) > 1:
        base_gm = float(rows[0]["geomean_ipc"])
        prev_gm = float(rows[-2]["geomean_ipc"])
        print(f"  vs baseline: {((gm / base_gm) - 1.0) * 100:+.1f}% ({gm / base_gm:.2f}x)")
        print(f"  vs previous: {((gm / prev_gm) - 1.0) * 100:+.1f}%")
    print(f"Updated perf/history.csv and perf/HISTORY.md")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
