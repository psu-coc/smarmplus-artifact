#!/usr/bin/env python3
"""Reproduce the deadline-miss ratios (DMR) reported in the paper
(Table 1 and Table 6) from the raw formal_dmr.csv blocks in logs/.

Paper definition ("fixed formal DMR"):
  N_jobs = periodic releases whose deadline (D = P) falls inside the
           observation window [T0, Tend), on the nominal release grid
           r_k = r_0 + k*P of each task.
  N_miss = N_jobs - (# ontime rows): late, incomplete, and releases that
           never executed inside the window (SysTick starvation) all count
           as misses.
  DMR    = N_miss / N_jobs

The per-capture SUMMARY.md files under logs/ report the raw observed-row
ratio missed/eligible instead, whose denominator only counts releases that
actually appeared in the capture. Both use the same raw rows.

Usage:  python3 scripts/reproduce_paper_dmr.py [--csv out.csv]
"""
import argparse
import collections
import csv
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOGS = ROOT / "logs"
BLOCK = re.compile(r"BEGIN formal_dmr\.csv\r?\n(.*?)END formal_dmr\.csv", re.S)
MODES = {"original": "SMARM", "prng": "SMARM+PRNG", "fpe": "SMARM+FPE",
         "no-att": "no-att", "noattest": "no-att"}


def _summarise(header, rows):
    """rows: list of split CSV rows; header: column names (schema differs
    between captures: dual-10 Hz FreeRTOS logs omit tick0_tim2_us)."""
    ix = {name: i for i, name in enumerate(header)}
    out = {}
    by_task = collections.defaultdict(list)
    for r in rows:
        if len(r) >= len(header):
            by_task[r[ix["task"]]].append(r)
    for task, rs in by_task.items():
        t0 = int(rs[0][ix["T0_us"]])
        tend = int(rs[0][ix["Tend_us"]])
        period = int(rs[0][ix["period_us"]])
        first = [int(r[ix["r_us"]]) for r in rs if int(r[ix["job_id"]]) == 0]
        r0 = min(first) if first else int(rs[0][ix["r_us"]])
        # releases r0 + k*P with r >= T0 and deadline r + P <= Tend
        k_first = max(0, math.ceil((t0 - r0) / period))
        k_last = math.floor((tend - r0) / period) - 1
        n_jobs = max(0, k_last - k_first + 1)
        status = collections.Counter(r[ix["status"]] for r in rs)
        out[task] = {"ontime": status["ontime"], "n_jobs": n_jobs,
                     "eligible": sum(v for k, v in status.items()
                                     if k != "censored"),
                     "status": dict(status)}
    return out


def parse_capture(path):
    """Return {task: {"ontime", "n_jobs", "eligible", "status"}} or None.

    Accepts a standalone *_formal_dmr.csv or a UART capture (.txt/.bin)
    carrying a BEGIN/END formal_dmr.csv block (the last block is used)."""
    text = path.read_bytes().decode("latin1")
    if path.suffix == ".csv":
        lines = [l.strip() for l in text.splitlines() if l.strip()]
    else:
        blocks = BLOCK.findall(text)
        if not blocks:
            return None
        lines = [l.strip() for l in blocks[-1].splitlines() if l.strip()]
    if not lines or not lines[0].startswith("task,"):
        return None
    header = lines[0].split(",")
    return _summarise(header, [l.split(",") for l in lines[1:]])


def classify(path):
    """Map a capture path to (os, workload, mode, B) or None."""
    p = path.as_posix()
    m = None
    if "/freertos/" in p:
        osname = "FreeRTOS"
        m = re.search(r"/dmr_Wheel(\d+)Hz/", p)
        # Prefer wall300 (~3000 releases) for Table 1 10 Hz; skip legacy wall30.
        if "single_wheel_10Hz_wall300" in p:
            wl = "single-10Hz"
        elif "single_wheel_10Hz_wall30" in p:
            return None
        elif m:
            wl = f"single-{m.group(1)}Hz"
        elif "/dmr_10Hz10Hz/" in p:
            wl = "dual-10Hz"
        elif "dual_100Hz100Hz_wall10" in p or "/dmr_100Hz100Hz/" in p:
            wl = "dual-100Hz"
        elif "/dmr_1000Hz1000Hz/" in p or "dmr_1000Hz1000Hz_noattest" in p:
            wl = "dual-1000Hz"
        else:
            return None
        if "noattest" in p:
            return osname, wl, "no-att", None
        m = re.search(r"(original|prng|fpe)_B(\d+)", p)
        if not m or "restore_" in p:
            return None
        return osname, wl, MODES[m.group(1)], int(m.group(2))
    if "/zephyr/" in p:
        osname = "Zephyr/TF-M"
        name = path.stem
        # Table 1 10 Hz uses wall300/ (~3000 releases). Skip legacy top-level
        # hz10_* wall30 captures under zephyr_single_wheel_dmr/raw/.
        if "zephyr_single_wheel_dmr" in p:
            if "/wall300/" in p:
                hz = re.match(r"hz(\d+)_", name).group(1)
                wl = f"single-{hz}Hz"
            elif re.match(r"hz10_", name):
                return None
            else:
                hz = re.match(r"hz(\d+)_", name).group(1)
                wl = f"single-{hz}Hz"
        elif "zephyr_dmr_gap_fill" in p:
            hz = re.match(r"hz(\d+)_", name).group(1)
            wl = f"dual-{hz}Hz"
        elif "/dmr_1000Hz1000Hz/" in p:
            wl = "dual-1000Hz"
        else:
            return None
        if "no-att" in name:
            return osname, wl, "no-att", None
        m = re.search(r"(original|prng|fpe)_b(\d+)", name)
        return (osname, wl, MODES[m.group(1)], int(m.group(2))) if m else None
    return None


def run_index(path):
    """Repetition index from an _rN folder/file name (1 if none)."""
    m = re.search(r"_r(\d+)(?:_|/|$)", path.relative_to(LOGS).as_posix())
    return int(m.group(1)) if m else 1


def collect():
    """Return (cells, reps).

    cells[key] is the capture reported in the paper: run 1 (r1), preferring
    the standalone *_formal_dmr.csv over the UART block of the same run.
    reps[key] lists every repetition (r1..rN) for the consistency check."""
    cells = {}
    reps = collections.defaultdict(dict)
    for path in sorted(LOGS.rglob("*")):
        if not path.is_file() or not (path.name.endswith("_uart_capture.txt")
                                      or path.suffix == ".bin"
                                      or path.name.endswith("formal_dmr.csv")):
            continue
        key = classify(path)
        if key is None:
            continue
        res = parse_capture(path)
        if res is None and path.suffix == ".csv":
            continue
        if res is None:
            continue
        src = path.relative_to(ROOT).as_posix()
        r = run_index(path)
        prev = reps[key].get(r)
        if prev is None or src.endswith("formal_dmr.csv"):
            reps[key][r] = (src, res)
    for key, runs in reps.items():
        cells[key] = runs[min(runs)]
    return cells, reps


def dmr(task):
    return (task["n_jobs"] - task["ontime"]) / task["n_jobs"]


def floor3(x):
    return math.floor(x * 1000 + 1e-9) / 1000


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", help="write every cell to this CSV")
    args = ap.parse_args()
    cells, reps = collect()

    if args.csv:
        with open(args.csv, "w", newline="") as f:
            w = csv.writer(f)
            w.writerow(["os", "workload", "mode", "B", "task", "n_jobs",
                        "ontime", "fixed_formal_dmr", "eligible",
                        "observed_dmr", "status", "source"])
            for (osn, wl, mode, b), (src, res) in sorted(
                    cells.items(), key=lambda kv: str(kv[0])):
                for t, v in sorted(res.items()):
                    obs = ((v["eligible"] - v["ontime"]) / v["eligible"]
                           if v["eligible"] else float("nan"))
                    w.writerow([osn, wl, mode, b, t, v["n_jobs"], v["ontime"],
                                f"{dmr(v):.6f}", v["eligible"], f"{obs:.6f}",
                                v["status"], src])

    def get(osn, wl, mode, b):
        return cells.get((osn, wl, mode, b))

    missing = []

    print("=== Table 1: single-task Speed Sensor (wheel), fixed formal DMR ===")
    print(f"{'OS':12} {'Freq':8} {'N_jobs':>7} {'no-att':>7} "
          f"{'B<=1024 (max)':>14} {'B=2048':>8} {'B=4096':>8}")
    for osn in ("FreeRTOS", "Zephyr/TF-M"):
        for hz in (10, 100, 1000):
            wl = f"single-{hz}Hz"
            na = get(osn, wl, "no-att", None)
            small = [get(osn, wl, "SMARM", b) for b in (64, 128, 256, 512, 1024)]
            small = [c for c in small if c]
            big = [get(osn, wl, "SMARM", b) for b in (2048, 4096)]
            if not (na or small or any(big)):
                missing.append(f"Table 1: {osn} {hz} Hz (no captures)")
                print(f"{osn:12} {hz:>4} Hz   -- no captures in logs/ --")
                continue
            nj = (na or small[0])[1]["wheel"]["n_jobs"]
            s_na = f"{dmr(na[1]['wheel']):.4f}" if na else "n/a"
            s_small = (f"{max(dmr(c[1]['wheel']) for c in small):.4f}"
                       f" ({len(small)}B)") if small else "n/a"
            s_big = [f"{dmr(c[1]['wheel']):.4f}" if c else "n/a" for c in big]
            print(f"{osn:12} {hz:>4} Hz {nj:>7} {s_na:>7} {s_small:>14} "
                  f"{s_big[0]:>8} {s_big[1]:>8}")

    print("\n=== Appendix C: FreeRTOS dual Sonar+Speed, baseline SMARM sweep "
          "(B = 64..4096), fixed formal DMR ===")
    for hz in (10, 100):
        wl = f"dual-{hz}Hz"
        na = get("FreeRTOS", wl, "no-att", None)
        rows = {b: get("FreeRTOS", wl, "SMARM", b)
                for b in (64, 128, 256, 512, 1024, 2048, 4096)}
        if not na and not any(rows.values()):
            missing.append(f"Appendix C sweep: FreeRTOS dual {hz} Hz (no captures)")
            print(f"{hz:>4} Hz  -- no captures in logs/ --")
            continue
        have = [b for b, c in rows.items() if c]
        small = [max(dmr(t) for t in rows[b][1].values())
                 for b in have if b <= 1024]
        big = [max(dmr(t) for t in rows[b][1].values())
               if rows[b] else float("nan") for b in (2048, 4096)]
        bigmin = [min(dmr(t) for t in rows[b][1].values())
                  if rows[b] else float("nan") for b in (2048, 4096)]
        nj = {t: v["n_jobs"] for t, v in (na or rows[have[0]])[1].items()}
        print(f"{hz:>4} Hz  N_jobs/task={nj}  B in {have}")
        print(f"        no-att max={max(dmr(t) for t in na[1].values()):.4f}"
              if na else "        no-att n/a")
        print(f"        B<=1024 max={max(small):.4f}" if small else
              "        B<=1024 n/a")
        print(f"        B=2048 min/max over tasks = {bigmin[0]:.4f}/{big[0]:.4f}"
              f"   B=4096 min/max = {bigmin[1]:.4f}/{big[1]:.4f}")

    print("\n=== Table 6: dual Sonar+Speed, all schemes; min over tasks and "
          "schemes, floored to 3 decimals ===")
    print(f"{'Freq':8} {'OS':12} {'B=1024 max':>10} "
          f"{'B=2048 min':>11} {'(floor)':>8} {'B=4096 min':>11} {'(floor)':>8}"
          "  schemes present")
    overall = []
    for hz in (10, 100, 1000):
        for osn in ("FreeRTOS", "Zephyr/TF-M"):
            wl = f"dual-{hz}Hz"
            line = f"{hz:>4} Hz  {osn:12}"
            present = []
            vals = {}
            for b in (1024, 2048, 4096):
                ds = []
                for mode in ("SMARM", "SMARM+PRNG", "SMARM+FPE"):
                    c = get(osn, wl, mode, b)
                    if c:
                        ds += [dmr(t) for t in c[1].values()]
                        present.append(f"{mode[6:] or 'orig'}{b}")
                vals[b] = ds
            if not any(vals.values()):
                missing.append(f"Table 6: {osn} dual {hz} Hz (no captures)")
                print(line + "   -- no captures in logs/ --")
                continue
            m1 = f"{max(vals[1024]):.4f}" if vals[1024] else "n/a"
            out = [m1]
            for b in (2048, 4096):
                if vals[b]:
                    mn = min(vals[b])
                    overall.append(mn)
                    out += [f"{mn:.4f}", f"{floor3(mn):.3f}"]
                else:
                    out += ["n/a", ""]
            n_expect = 9
            line += (f" {out[0]:>10} {out[1]:>11} {out[2]:>8} {out[3]:>11}"
                     f" {out[4]:>8}  {len(present)}/{n_expect}")
            if len(present) < n_expect:
                missing.append(f"Table 6: {osn} dual {hz} Hz has "
                               f"{len(present)}/{n_expect} scheme-B cells")
            print(line)
    if overall:
        print(f"\nTable 6 / Appendix C: minimum DMR at B>=2048 = "
              f"{min(overall):.4f} ({100 * min(overall):.2f}%), floored "
              f"{100 * floor3(min(overall)):.1f}%")

    multi = {k: v for k, v in reps.items() if len(v) > 1}
    if multi:
        diff = []
        for key, runs in sorted(multi.items(), key=lambda kv: str(kv[0])):
            ref = {t: dmr(v) for t, v in runs[min(runs)][1].items()}
            for r, (src, res) in runs.items():
                if {t: dmr(v) for t, v in res.items()} != ref:
                    diff.append((key, r))
        print(f"\nRepetition check: {len(multi)} cells have r1..rN captures; "
              f"{'all repetitions give identical DMR to r1' if not diff else 'DIFFERENT: ' + str(diff)}")

    if missing:
        print("\nNOT REPRODUCIBLE FROM logs/ (captures absent):")
        for m in missing:
            print("  -", m)
    else:
        print("\nAll Table 1/6 cells are reproducible from logs/ "
              "(0 missing).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
