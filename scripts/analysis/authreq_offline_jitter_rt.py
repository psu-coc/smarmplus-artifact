#!/usr/bin/env python3
"""Offline inter-start jitter + response-time from AuthReq Dual DMR UART logs.

Does not flash hardware. Does not edit the manuscript.

Sources (FreeRTOS AuthReq Dual-1000Hz):
  thesis/03_rt_experiment/authreq_256k_sweep/multitask_1000Hz1000Hz/*/uart_capture.txt
    embedded BEGIN formal_dmr.csv ... END formal_dmr.csv

No-attestation baseline (same Dual-1000Hz formal schema; pre-AuthReq Step 5E):
  .../key_separation/ns256/additional_eval/dmr/raw/dmr_1000Hz1000Hz_noattest_r1/formal_dmr.csv

Metrics (per task, jobs with observed start s_us > 0):
  inter-start jitter: | (s_i - s_{i-1}) - P |  (pairs among starts[1:], Zephyr/FreeRTOS dual package rule)
  response time:      f_us - r_us   for jobs with f_us > 0  (nominal release -> completion)
  start delay:        s_us - r_us   for jobs with s_us > 0  (nominal release -> start)
"""
from __future__ import annotations

import csv
import math
import statistics
import sys
from collections import defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
AUTHREQ_MT = REPO / "logs" / "freertos" / "dmr_1000Hz1000Hz"
NOATTEST = (
    REPO
    / "logs"
    / "freertos"
    / "dmr_baseline"
    / "dmr_1000Hz1000Hz_noattest_r1_formal_dmr.csv"
)
OUT_DIR = HERE / "out"
OUT_CSV = OUT_DIR / "authreq_dual1000_jitter_rt_summary.csv"

PERIOD_US = 1000
TASKS = ("sonar", "wheel")  # wheel == Speed Sensor in these captures


def percentile_type7(sorted_vals: list[float], p: float) -> float:
    n = len(sorted_vals)
    if n == 0:
        return float("nan")
    if n == 1:
        return float(sorted_vals[0])
    h = 1 + (n - 1) * p
    lo = max(0, min(n - 1, int(math.floor(h)) - 1))
    hi = max(0, min(n - 1, int(math.ceil(h)) - 1))
    if lo == hi:
        return float(sorted_vals[lo])
    frac = h - math.floor(h)
    return float(sorted_vals[lo] * (1 - frac) + sorted_vals[hi] * frac)


def stats(vals: list[float]) -> dict:
    if not vals:
        return {
            "n": 0,
            "mean": float("nan"),
            "p95": float("nan"),
            "p99": float("nan"),
            "max": float("nan"),
        }
    s = sorted(vals)
    return {
        "n": len(vals),
        "mean": statistics.fmean(vals),
        "p95": percentile_type7(s, 0.95),
        "p99": percentile_type7(s, 0.99),
        "max": float(max(vals)),
    }


def interstart_jitter(starts: list[int], period_us: int) -> dict:
    starts = sorted(starts)
    n = len(starts)
    if n < 3:
        return stats([])
    jitters = [abs((starts[i] - starts[i - 1]) - period_us) for i in range(2, n)]
    return stats([float(x) for x in jitters])


def parse_formal_rows_from_uart(path: Path) -> list[dict]:
    text = path.read_text(encoding="utf-8", errors="replace")
    begin = text.find("BEGIN formal_dmr.csv")
    end = text.find("END formal_dmr.csv")
    if begin < 0 or end < 0 or end <= begin:
        raise SystemExit(f"missing formal_dmr block: {path}")
    block = [
        ln
        for ln in text[begin:end].splitlines()
        if ln.strip() and not ln.startswith("BEGIN ")
    ]
    if not block or not block[0].startswith("task,"):
        raise SystemExit(f"no formal_dmr header: {path}")
    return [r for r in csv.DictReader(block) if r.get("task")]


def parse_formal_csv(path: Path) -> list[dict]:
    lines = [
        ln for ln in path.read_text(encoding="utf-8", errors="replace").splitlines() if ln.strip()
    ]
    reader = csv.DictReader(lines)
    return [r for r in reader if r.get("task")]


def analyze_rows(rows: list[dict], task: str) -> dict:
    t0 = int(rows[0]["T0_us"])
    tend = int(rows[0]["Tend_us"])
    period = int(rows[0]["period_us"])
    task_rows = [r for r in rows if r["task"] == task]
    # observed starts inside observation window
    starts = []
    resp = []
    delay = []
    for r in task_rows:
        s = int(r["s_us"])
        f = int(r["f_us"])
        rel = int(r["r_us"])
        if s > 0 and t0 <= s < tend:
            starts.append(s)
            delay.append(float(s - rel))
        if f > 0 and t0 <= s < tend:  # completed jobs that started in window
            resp.append(float(f - rel))
    return {
        "period_us": period,
        "jobs_recorded": len(task_rows),
        "starts_in_window": len(starts),
        "jitter": interstart_jitter(starts, period),
        "response": stats(resp),
        "start_delay": stats(delay),
    }


def discover_authreq_cells() -> list[tuple[str, int, Path]]:
    cells = []
    for d in sorted(AUTHREQ_MT.glob("authreq_mt1000_m*_B*")):
        name = d.name
        # authreq_mt1000_m0_original_B1024
        parts = name.split("_")
        mode = parts[3]  # original/prng/fpe
        b = int(parts[4][1:])  # B1024 -> 1024
        uart = d / f"{name}_uart_capture.txt"
        if uart.is_file():
            cells.append((mode, b, uart))
    return cells


def fmt(x: float) -> str:
    if x != x:  # NaN
        return "n/a"
    if abs(x) >= 100:
        return f"{x:.1f}"
    return f"{x:.2f}"


def main() -> int:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    inventory = []
    results = []

    print("=== Inventory ===")
    cells = discover_authreq_cells()
    print(f"FreeRTOS AuthReq Dual-1000Hz formal_dmr UART cells: {len(cells)}")
    for mode, b, path in cells:
        inventory.append(
            {
                "os": "FreeRTOS",
                "campaign": "AuthReq Dual-1000Hz",
                "mode": mode,
                "B": b,
                "path": str(path),
                "fields": "r_us,d_us,s_us,f_us (+sched_wake_tick,status)",
            }
        )
        print(f"  {mode:8s} B={b:<4d}  {path.name}")

    print()
    print("Single-task AuthReq Speed Sensor DMR with formal_dmr: NOT FOUND under authreq_256k_sweep/")
    print("Zephyr/TF-M AuthReq DMR formal_dmr logs: NOT FOUND in workspace / D:\\smarm AuthReq trees")
    print(f"No-attest Dual-1000Hz baseline CSV: {NOATTEST.is_file()} -> {NOATTEST}")
    print()

    # no-attest baseline
    if not NOATTEST.is_file():
        raise SystemExit("missing noattest formal_dmr.csv")
    base_rows = parse_formal_csv(NOATTEST)
    for task in TASKS:
        a = analyze_rows(base_rows, task)
        results.append(
            {
                "source": "noattest_preAuthReq_Dual1000",
                "os": "FreeRTOS",
                "mode": "noattest",
                "B": 0,
                "task": task,
                "bucket": "baseline",
                **_flat(a),
            }
        )

    for mode, b, uart in cells:
        rows = parse_formal_rows_from_uart(uart)
        bucket = "B<=1024" if b <= 1024 else "B>=2048"
        for task in TASKS:
            a = analyze_rows(rows, task)
            results.append(
                {
                    "source": "AuthReq_Dual1000",
                    "os": "FreeRTOS",
                    "mode": mode,
                    "B": b,
                    "task": task,
                    "bucket": bucket,
                    **_flat(a),
                }
            )

    with OUT_CSV.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(results[0].keys()))
        w.writeheader()
        w.writerows(results)

    # Concise printable summary: Speed Sensor (wheel) primary + sonar
    print("=== Summary (µs): inter-start jitter | response time (f-r) ===")
    print("Baseline = Dual-1000Hz no-attest formal_dmr (pre-AuthReq schema-matched).")
    print()
    header = (
        f"{'cfg':<28s} {'task':<6s} "
        f"{'jit_mean':>8s} {'jit_p95':>8s} {'jit_p99':>8s} {'jit_max':>8s} | "
        f"{'rt_mean':>8s} {'rt_p95':>8s} {'rt_p99':>8s} {'rt_max':>8s}  n_jit/n_rt"
    )
    print(header)
    print("-" * len(header))

    def show(row: dict) -> None:
        label = (
            "noattest"
            if row["mode"] == "noattest"
            else f"{row['mode']} B={row['B']}"
        )
        print(
            f"{label:<28s} {row['task']:<6s} "
            f"{fmt(row['jit_mean']):>8s} {fmt(row['jit_p95']):>8s} "
            f"{fmt(row['jit_p99']):>8s} {fmt(row['jit_max']):>8s} | "
            f"{fmt(row['rt_mean']):>8s} {fmt(row['rt_p95']):>8s} "
            f"{fmt(row['rt_p99']):>8s} {fmt(row['rt_max']):>8s}  "
            f"{row['jit_n']}/{row['rt_n']}"
        )

    # order: baseline, then B=1024 modes, then 2048, 4096
    order_b = [0, 1024, 2048, 4096]
    order_mode = ["noattest", "original", "prng", "fpe"]
    for b in order_b:
        for mode in order_mode:
            for task in TASKS:
                for row in results:
                    if row["B"] == b and row["mode"] == mode and row["task"] == task:
                        show(row)

    # Bucket rollup for Speed Sensor (wheel) across modes at operating point
    print()
    print("=== Bucket rollup (FreeRTOS AuthReq Dual-1000Hz, task=wheel/Speed Sensor) ===")
    print(f"{'bucket':<12s} {'mode':<10s} {'jit_mean':>8s} {'jit_p95':>8s} {'rt_mean':>8s} {'rt_p95':>8s} {'rt_max':>8s}")
    for row in results:
        if row["task"] != "wheel":
            continue
        if row["mode"] == "noattest" or row["B"] in (1024, 2048, 4096):
            bucket = "baseline" if row["mode"] == "noattest" else row["bucket"]
            print(
                f"{bucket:<12s} {row['mode']:<10s} "
                f"{fmt(row['jit_mean']):>8s} {fmt(row['jit_p95']):>8s} "
                f"{fmt(row['rt_mean']):>8s} {fmt(row['rt_p95']):>8s} {fmt(row['rt_max']):>8s}"
            )

    print()
    print(f"Wrote {OUT_CSV}")
    return 0


def _flat(a: dict) -> dict:
    return {
        "period_us": a["period_us"],
        "jobs_recorded": a["jobs_recorded"],
        "starts_in_window": a["starts_in_window"],
        "jit_n": a["jitter"]["n"],
        "jit_mean": a["jitter"]["mean"],
        "jit_p95": a["jitter"]["p95"],
        "jit_p99": a["jitter"]["p99"],
        "jit_max": a["jitter"]["max"],
        "rt_n": a["response"]["n"],
        "rt_mean": a["response"]["mean"],
        "rt_p95": a["response"]["p95"],
        "rt_p99": a["response"]["p99"],
        "rt_max": a["response"]["max"],
        "delay_n": a["start_delay"]["n"],
        "delay_mean": a["start_delay"]["mean"],
        "delay_p95": a["start_delay"]["p95"],
        "delay_p99": a["start_delay"]["p99"],
        "delay_max": a["start_delay"]["max"],
    }


if __name__ == "__main__":
    raise SystemExit(main())
