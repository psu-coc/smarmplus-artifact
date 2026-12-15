#!/usr/bin/env python3
"""Generate Section-4 Original-SMARM FAR figures (FreeRTOS + Zephyr).

Single metric for every frequency and both RTOS (no cap, no round-up,
no frequency-specific transform, no integer-truncated expected count):

  FAR_round = actual_count / (frequency_hz * duration_seconds)
  FAR_mean  = mean(FAR_round over 10 rounds)

FreeRTOS: post_advisor_bc_v1 far_rounds_continuous.csv
          (actual_count, runtime_ms_floor).
Zephyr:   Gate-2 DWT progress-ledger.json
          (actual, duration_ms) — not firmware far_x10000.

Usage (from repository root):
  python scripts/figures/gen_far_smarm_figures.py
"""
from __future__ import annotations

import csv
import hashlib
import json
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np

REPO = Path(__file__).resolve().parents[2]
OUT_DIR = REPO / "scripts" / "figures" / "out"
OUT_DIR.mkdir(parents=True, exist_ok=True)
FREERTOS_ROUNDS = REPO / "logs" / "freertos" / "far_continuous" / "far_rounds_continuous.csv"
FREERTOS_COMPARISON = REPO / "logs" / "freertos" / "far_continuous" / "far_comparison.csv"
ZEPHYR_DWT_LEDGER = REPO / "logs" / "zephyr" / "far" / "progress-ledger.json"

BLOCK_SIZES = [64, 128, 256, 512, 1024, 2048, 4096]
FREQS = [10, 100, 1000]
MODE = "original"
N_ROUNDS = 10
EQUALITY_TOL = 1e-9

C_FREERTOS = "#0072B2"
C_ZEPHYR = "#E87722"

FORMULA = "FAR = actual_count / (f * duration_s); plot = mean over 10 rounds; uncapped"


def far_continuous(actual: float, freq: int, duration_ms: float) -> float:
    duration_s = float(duration_ms) / 1000.0
    if duration_s <= 0:
        raise ValueError(f"non-positive duration_ms={duration_ms}")
    return float(actual) / (float(freq) * duration_s)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _cell_stats(rounds: list[float], source: str, region: str) -> dict:
    arr = np.asarray(rounds, dtype=float)
    return {
        "far_mean": float(np.mean(arr)),
        "far_sd": float(np.std(arr, ddof=1)) if len(arr) > 1 else 0.0,
        "n_rounds": len(arr),
        "far_min": float(np.min(arr)),
        "far_max": float(np.max(arr)),
        "rounds": [float(x) for x in arr],
        "source": source,
        "formula": FORMULA,
        "region": region,
    }


def load_freertos_continuous(rounds_path: Path) -> dict[tuple[int, int], dict]:
    buckets: dict[tuple[int, int], list[float]] = defaultdict(list)
    with rounds_path.open(newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            if row["mode"] != MODE or int(row["farref"]) != 0:
                continue
            freq = int(row["freq_hz"])
            b = int(row["B"])
            if freq not in FREQS or b not in BLOCK_SIZES:
                continue
            buckets[(freq, b)].append(
                far_continuous(
                    float(row["actual_count"]),
                    freq,
                    float(row["runtime_ms_floor"]),
                )
            )

    out: dict[tuple[int, int], dict] = {}
    missing = []
    for freq in FREQS:
        for b in BLOCK_SIZES:
            key = (freq, b)
            vals = buckets.get(key, [])
            if not vals:
                missing.append(key)
                continue
            if len(vals) != N_ROUNDS:
                raise SystemExit(f"FreeRTOS round-count != {N_ROUNDS}: {key} ({len(vals)})")
            out[key] = _cell_stats(
                vals,
                str(rounds_path),
                "NS256 0x08040000/0x40000",
            )
    if missing:
        raise SystemExit(f"FreeRTOS missing cells: {missing}")
    return out


def crosscheck_comparison(freertos: dict, comparison_path: Path) -> list[str]:
    notes = []
    with comparison_path.open(newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            if row["mode"] != MODE or int(row["farref"]) != 0:
                continue
            key = (int(row["freq_hz"]), int(row["B"]))
            if key not in freertos:
                continue
            ref = float(row["far_continuous_mean"])
            got = freertos[key]["far_mean"]
            if abs(ref - got) > 5e-6:
                notes.append(
                    f"crosscheck delta {key}: rounds_mean={got:.9f} comparison={ref:.9f}"
                )
    return notes


def load_zephyr_dwt_ledger(ledger_path: Path) -> tuple[dict[tuple[int, int], dict], str]:
    data = json.loads(ledger_path.read_text(encoding="utf-8"))
    completed = data.get("completed") or {}
    out: dict[tuple[int, int], dict] = {}
    missing: list[tuple[int, int]] = []
    for freq in FREQS:
        for b in BLOCK_SIZES:
            key_name = f"original-b{b}-{freq}hz"
            cell = completed.get(key_name)
            if cell is None:
                missing.append((freq, b))
                continue
            if not cell.get("pass"):
                raise SystemExit(f"Zephyr cell not PASS: {key_name}")
            if str(cell.get("mode", "")).lower() not in ("original", MODE):
                raise SystemExit(
                    f"Zephyr cell mode != Original: {key_name} ({cell.get('mode')})"
                )
            rounds = cell.get("rounds") or []
            if len(rounds) != N_ROUNDS:
                raise SystemExit(
                    f"Zephyr round-count != {N_ROUNDS}: {key_name} ({len(rounds)})"
                )
            vals = [
                far_continuous(float(r["actual"]), freq, float(r["duration_ms"]))
                for r in rounds
            ]
            out[(freq, b)] = _cell_stats(
                vals,
                str(ledger_path),
                "NS256 0x08040000-0x0807ffff (FAR_START)",
            )
            out[(freq, b)]["cell"] = key_name
    if missing:
        raise SystemExit(f"Zephyr ledger incomplete; missing Original cells: {missing}")
    return out, "Zephyr Gate-2 ledger: continuous FAR mean only (uncapped)."


def export_zephyr_aggregate_csv(zephyr: dict, path: Path) -> None:
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(
            [
                "freq_hz",
                "mode",
                "B",
                "far_continuous_mean",
                "n_rounds",
                "far_min",
                "far_max",
                "region",
                "formula",
                "source",
            ]
        )
        for freq in FREQS:
            for b in BLOCK_SIZES:
                z = zephyr[(freq, b)]
                w.writerow(
                    [
                        freq,
                        MODE,
                        b,
                        f"{z['far_mean']:.9f}",
                        z["n_rounds"],
                        f"{z['far_min']:.9f}",
                        f"{z['far_max']:.9f}",
                        z["region"],
                        z["formula"],
                        z["source"],
                    ]
                )


def write_rounds_audit(freertos: dict, zephyr: dict, path: Path) -> None:
    """Raw per-round continuous FAR for both RTOS (no transform)."""
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["rtos", "freq_hz", "B", "round", "far_continuous"])
        for rtos, data in (("freertos", freertos), ("zephyr", zephyr)):
            for freq in FREQS:
                for b in BLOCK_SIZES:
                    for i, val in enumerate(data[(freq, b)]["rounds"], start=1):
                        w.writerow([rtos, freq, b, i, f"{val:.12f}"])


def write_audit_table(freertos: dict, zephyr: dict, path: Path) -> None:
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(
            [
                "freq_hz",
                "B",
                "freertos_far_continuous_mean",
                "freertos_n_rounds",
                "freertos_min",
                "freertos_max",
                "zephyr_far_continuous_mean",
                "zephyr_n_rounds",
                "zephyr_min",
                "zephyr_max",
            ]
        )
        for freq in FREQS:
            for b in BLOCK_SIZES:
                fr = freertos[(freq, b)]
                zr = zephyr[(freq, b)]
                w.writerow(
                    [
                        freq,
                        b,
                        f"{fr['far_mean']:.9f}",
                        fr["n_rounds"],
                        f"{fr['far_min']:.9f}",
                        f"{fr['far_max']:.9f}",
                        f"{zr['far_mean']:.9f}",
                        zr["n_rounds"],
                        f"{zr['far_min']:.9f}",
                        f"{zr['far_max']:.9f}",
                    ]
                )


def assert_plot_equals_audit(
    plotted: dict[int, dict[str, np.ndarray]], audit_path: Path
) -> None:
    """Every plotted cell must match audit CSV within EQUALITY_TOL."""
    by_key: dict[tuple[int, int], dict[str, float]] = {}
    with audit_path.open(newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            key = (int(row["freq_hz"]), int(row["B"]))
            by_key[key] = {
                "freertos": float(row["freertos_far_continuous_mean"]),
                "zephyr": float(row["zephyr_far_continuous_mean"]),
            }
    mismatches = []
    for freq, series in plotted.items():
        for i, b in enumerate(BLOCK_SIZES):
            key = (freq, b)
            audit = by_key[key]
            for name, arr in (("freertos", series["y_f"]), ("zephyr", series["y_z"])):
                got = float(arr[i])
                ref = audit[name]
                if abs(got - ref) > EQUALITY_TOL:
                    mismatches.append((key, name, got, ref, abs(got - ref)))
    if mismatches:
        raise SystemExit(f"plotted != audit (tol={EQUALITY_TOL}): {mismatches}")


def plot_freq(freq: int, freertos: dict, zephyr: dict, out_stem: Path) -> dict:
    """Plot one FAR panel sized for a 0.32\\linewidth three-in-a-row layout."""
    x = np.arange(len(BLOCK_SIZES))
    y_f = np.array([freertos[(freq, b)]["far_mean"] for b in BLOCK_SIZES], dtype=float)
    y_z = np.array([zephyr[(freq, b)]["far_mean"] for b in BLOCK_SIZES], dtype=float)
    sd_f = np.array([freertos[(freq, b)]["far_sd"] for b in BLOCK_SIZES], dtype=float)
    sd_z = np.array([zephyr[(freq, b)]["far_sd"] for b in BLOCK_SIZES], dtype=float)

    # Compact single-column panels: readable labels, fixed 0.4 y-ticks, no legend.
    ymax = 1.2
    yticks = [0.0, 0.4, 0.8, 1.2]

    plt.rcParams.update(
        {
            "font.family": "serif",
            "font.size": 11,
            "axes.labelsize": 12,
            "xtick.labelsize": 10,
            "ytick.labelsize": 10,
            "axes.linewidth": 1.0,
            "pdf.fonttype": 42,
            "ps.fonttype": 42,
        }
    )
    fig, ax = plt.subplots(figsize=(3.2, 2.6), constrained_layout=True)
    ax.errorbar(
        x,
        y_f,
        yerr=sd_f,
        linestyle="-",
        linewidth=1.8,
        color=C_FREERTOS,
        marker="o",
        markersize=5.5,
        markerfacecolor=C_FREERTOS,
        markeredgewidth=0,
        capsize=2.2,
        capthick=0.9,
        elinewidth=0.9,
    )
    ax.errorbar(
        x,
        y_z,
        yerr=sd_z,
        linestyle="--",
        linewidth=1.8,
        color=C_ZEPHYR,
        marker="s",
        markersize=5.5,
        markerfacecolor=C_ZEPHYR,
        markeredgewidth=0,
        capsize=2.2,
        capthick=0.9,
        elinewidth=0.9,
    )
    # Keep all tick marks; label only a sparse subset for 0.32\linewidth panels.
    labeled = {64, 256, 1024, 4096}
    ax.set_xticks(x)
    ax.set_xticklabels(
        [str(b) if b in labeled else "" for b in BLOCK_SIZES],
        rotation=0,
        ha="center",
    )
    ax.set_xlabel("Block Size (Bytes)")
    ax.set_ylabel("FAR")
    ax.set_ylim(0.0, ymax)
    ax.set_yticks(yticks)
    ax.set_facecolor("white")
    fig.patch.set_facecolor("white")
    ax.grid(True, linestyle=":", linewidth=0.7, alpha=0.75, color="#bbbbbb")
    ax.set_axisbelow(True)
    ax.tick_params(axis="both", labelsize=11, length=3.5, width=0.9)
    ax.tick_params(axis="x", which="major", pad=3)
    # Legend intentionally omitted: series described in the LaTeX figure caption.
    pdf = out_stem.with_suffix(".pdf")
    png = out_stem.with_suffix(".png")
    fig.savefig(pdf)
    fig.savefig(png, dpi=600)
    plt.close(fig)
    return {"pdf": pdf, "png": png, "ylim": (0.0, ymax), "y_f": y_f, "y_z": y_z}


def main() -> int:
    if not FREERTOS_ROUNDS.is_file():
        print(f"ERROR: missing FreeRTOS rounds CSV: {FREERTOS_ROUNDS}", file=sys.stderr)
        return 2
    if not ZEPHYR_DWT_LEDGER.is_file():
        print(f"ERROR: missing Zephyr ledger: {ZEPHYR_DWT_LEDGER}", file=sys.stderr)
        return 2

    freertos = load_freertos_continuous(FREERTOS_ROUNDS)
    notes = []
    if FREERTOS_COMPARISON.is_file():
        notes.extend(crosscheck_comparison(freertos, FREERTOS_COMPARISON))

    zephyr, zephyr_msg = load_zephyr_dwt_ledger(ZEPHYR_DWT_LEDGER)

    audit_csv = OUT_DIR / "far_smarm_values_audit.csv"
    rounds_csv = OUT_DIR / "far_smarm_rounds_continuous_audit.csv"
    zephyr_agg_csv = OUT_DIR / "zephyr_far_original_aggregate.csv"

    write_audit_table(freertos, zephyr, audit_csv)
    write_rounds_audit(freertos, zephyr, rounds_csv)
    export_zephyr_aggregate_csv(zephyr, zephyr_agg_csv)

    print("FreeRTOS continuous FAR cells:", len(freertos))
    print("Zephyr:", zephyr_msg)
    print("Transformations: NONE (no cap, no round-up, no freq-specific rule)")
    for n in notes:
        print("NOTE:", n)

    plotted: dict[int, dict[str, np.ndarray]] = {}
    ylims = {}
    # Paper figure names used by smarmplus_main.tex (Fig. 6, panels (a)-(c)).
    paper_names = {10: "far_10", 100: "far_100", 1000: "far_1000"}
    for freq in FREQS:
        for stem_name in (f"far_smarm_{freq}hz", paper_names[freq]):
            stem = OUT_DIR / stem_name
            meta = plot_freq(freq, freertos, zephyr, stem)
            print(f"Wrote {meta['pdf'].name} and {meta['png'].name} ylim={meta['ylim']}")
        plotted[freq] = {"y_f": meta["y_f"], "y_z": meta["y_z"]}
        ylims[freq] = meta["ylim"]

    assert_plot_equals_audit(plotted, audit_csv)
    print(f"Equality check PASS: plotted == audit within {EQUALITY_TOL}")

    print("Done. Audit:", audit_csv)
    print("Rounds audit:", rounds_csv)
    print("Zephyr source:", ZEPHYR_DWT_LEDGER)
    print("Y-limits:", ylims)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
