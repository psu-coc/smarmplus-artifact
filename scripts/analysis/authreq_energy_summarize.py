#!/usr/bin/env python3
"""Summarize AuthReq B=1024 FNB58 energy captures. Reads logs only."""
from __future__ import annotations

import csv
import re
import statistics
from pathlib import Path

BASE = Path(__file__).resolve().parents[1] / "authreq_256k_sweep" / "energy_fnb58"
MODES = [
    (0, "original", "SMARM"),
    (1, "prng", "SMARM+PRNG"),
    (2, "fpe", "SMARM+FPE"),
]
ERR = re.compile(r"AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|ABORT|SecureFault|HardFault")
ROUND = re.compile(r"Round (\d+): Runtime=(\d+) ms")


def load_meter(path: Path):
    rows = []
    with path.open(encoding="utf-8") as f:
        for r in csv.DictReader(f):
            rows.append(
                {
                    "t": float(r["t_mono_s"]),
                    "v": float(r["voltage_V"]),
                    "i": float(r["current_A"]),
                    "p": float(r["power_W"]),
                }
            )
    return rows


def load_uart(path: Path):
    out = []
    with path.open(encoding="utf-8") as f:
        for r in csv.DictReader(f):
            out.append((float(r["t_mono_s"]), r["line"]))
    return out


def meta_map(path: Path):
    m = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            m[k] = v
    return m


def integrate(meter, t0, t1):
    win = [s for s in meter if t0 <= s["t"] < t1 and s["v"] >= 1.0]
    if len(win) < 2:
        return None
    e = 0.0
    for a, b in zip(win, win[1:]):
        dt = b["t"] - a["t"]
        if dt > 0:
            e += 0.5 * (a["p"] + b["p"]) * dt
    if t1 > win[-1]["t"]:
        e += win[-1]["p"] * (t1 - win[-1]["t"])
    return {
        "n": len(win),
        "E_mJ": e * 1000.0,
        "P_mW": statistics.fmean(s["p"] for s in win) * 1000.0,
        "V": statistics.fmean(s["v"] for s in win),
        "I": statistics.fmean(s["i"] for s in win),
    }


def main():
    round_rows = []
    summary_rows = []
    for mode, name, label in MODES:
        tag = f"authreq_energy_m{mode}_{name}_B1024"
        d = BASE / tag
        meter = load_meter(d / f"{tag}_fnb58.csv")
        uart = load_uart(d / f"{tag}_uart_ts.csv")
        cap = meta_map(d / f"{tag}_capture_meta.txt")
        reset = float(cap["reset_mono_s"])
        text = (d / f"{tag}_uart.txt").read_text(encoding="utf-8", errors="replace")
        err_n = len(ERR.findall(text))
        runtimes = {int(m.group(1)): int(m.group(2)) for m in ROUND.finditer(text)}
        starts, ends = {}, {}
        for t, line in uart:
            ms = re.search(r"Attest_Start round=(\d+)", line)
            me = re.search(r"Attest_End round=(\d+)", line)
            if ms:
                starts[int(ms.group(1))] = t
            if me:
                ends[int(me.group(1))] = t
        first = starts[1]
        idle_t0 = max(0.3, first - 3.0)
        # Prefer the pre-reset window when it is at least 3 s (board idle, not attesting).
        if reset - 0.3 >= 3.0:
            idle_t0, idle_t1 = 0.3, reset
        else:
            idle_t0, idle_t1 = idle_t0, first
        idle = integrate(meter, idle_t0, idle_t1)
        idle_span = idle_t1 - idle_t0
        energies = []
        powers = []
        rts = []
        for r in range(1, 11):
            st = integrate(meter, starts[r], ends[r])
            dur_ms = (ends[r] - starts[r]) * 1000.0
            rt = runtimes[r]
            energies.append(st["E_mJ"])
            powers.append(st["P_mW"])
            rts.append(rt)
            round_rows.append(
                {
                    "mode": mode,
                    "mode_name": name,
                    "B": 1024,
                    "round": r,
                    "runtime_ms_uart": rt,
                    "host_duration_ms": f"{dur_ms:.2f}",
                    "duration_delta_ms": f"{dur_ms - rt:.2f}",
                    "energy_mJ": f"{st['E_mJ']:.3f}",
                    "mean_power_mW": f"{st['P_mW']:.2f}",
                    "V_mean": f"{st['V']:.4f}",
                    "I_mean_A": f"{st['I']:.5f}",
                    "n_samples": st["n"],
                    "idle_power_mW": f"{idle['P_mW']:.2f}",
                    "idle_window_s": f"{idle_span:.3f}",
                    "uart_error_lines": err_n,
                }
            )
        summary_rows.append(
            {
                "mode": mode,
                "mode_name": label,
                "B": 1024,
                "rounds": 10,
                "uart_error_lines": err_n,
                "runtime_ms_mean": f"{statistics.fmean(rts):.1f}",
                "runtime_ms_min": min(rts),
                "runtime_ms_max": max(rts),
                "mean_power_mW": f"{statistics.fmean(powers):.2f}",
                "idle_power_mW": f"{idle['P_mW']:.2f}",
                "idle_window_s": f"{idle_span:.3f}",
                "energy_mJ_mean": f"{statistics.fmean(energies):.3f}",
                "energy_mJ_min": f"{min(energies):.3f}",
                "energy_mJ_max": f"{max(energies):.3f}",
                "host_vs_uart_ms_mean": f"{statistics.fmean((ends[r] - starts[r]) * 1000.0 - runtimes[r] for r in range(1, 11)):.2f}",
                "attest_starts": len(starts),
                "attest_ends": len(ends),
            }
        )

    rounds_path = BASE / "authreq_energy_B1024_rounds.csv"
    sum_path = BASE / "authreq_energy_B1024_summary.csv"
    with rounds_path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(round_rows[0].keys()))
        w.writeheader()
        w.writerows(round_rows)
    with sum_path.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(summary_rows[0].keys()))
        w.writeheader()
        w.writerows(summary_rows)

    print("| Mode | Runtime mean (ms) | Mean power (mW) | Idle power (mW) | Energy mean / min / max (mJ) |")
    print("|---|---:|---:|---:|---|")
    for r in summary_rows:
        print(
            f"| {r['mode_name']} | {r['runtime_ms_mean']} | {r['mean_power_mW']} | "
            f"{r['idle_power_mW']} | {r['energy_mJ_mean']} / {r['energy_mJ_min']} / {r['energy_mJ_max']} |"
        )
    print(f"wrote {sum_path}")
    bad = [r for r in summary_rows if int(r["uart_error_lines"]) or int(r["attest_starts"]) != 10 or int(r["attest_ends"]) != 10]
    if bad:
        raise SystemExit(f"incomplete or error lines: {bad}")
    if any(float(r["idle_window_s"]) < 3.0 for r in summary_rows):
        raise SystemExit("idle window shorter than 3 s")


if __name__ == "__main__":
    main()
