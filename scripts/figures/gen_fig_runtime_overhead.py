"""Generate NS256 runtime-overhead figure from AuthReq FreeRTOS sweep means."""

from pathlib import Path
import csv

import matplotlib.pyplot as plt
import numpy as np


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
CSV_PATH = (
    REPO
    / "logs"
    / "freertos"
    / "far"
    / "summary"
    / "authreq_256k_sweep_summary.csv"
)
OUT_DIR = HERE / "out"
OUT_DIR.mkdir(parents=True, exist_ok=True)

BLOCK_SIZES = [64, 128, 256, 512, 1024, 2048, 4096]
FREQ_HZ = 1000
COLORS = {"prng": "#ff7f0e", "fpe": "#2ca02c"}
LABELS = {"prng": "SMARM+PRNG", "fpe": "SMARM+FPE"}

reader = list(csv.DictReader(CSV_PATH.open(newline="", encoding="utf-8")))


def mean_ms(mode: str, b: int) -> float:
    row = next(
        r
        for r in reader
        if r["mode_name"] == mode
        and int(r["freq_hz"]) == FREQ_HZ
        and int(r["B"]) == b
        and r["status"] == "OK"
    )
    return float(row["runtime_ms_mean"])


baseline = {b: mean_ms("original", b) for b in BLOCK_SIZES}
overhead = {
    mode: [
        100.0 * (mean_ms(mode, b) - baseline[b]) / baseline[b]
        for b in BLOCK_SIZES
    ]
    for mode in ("prng", "fpe")
}

plt.rcParams.update({
    "font.family": "serif",
    "font.size": 9,
    "axes.labelsize": 9,
    "legend.fontsize": 8,
    "xtick.labelsize": 8,
    "ytick.labelsize": 8,
    "axes.linewidth": 0.8,
    "pdf.fonttype": 42,
    "ps.fonttype": 42,
})

fig, ax = plt.subplots(figsize=(3.5, 2.5))
x = np.arange(len(BLOCK_SIZES))

ax.plot(x, overhead["prng"], color=COLORS["prng"], marker="o",
        linewidth=1.5, markersize=4.5, label=LABELS["prng"])
ax.plot(x, overhead["fpe"], color=COLORS["fpe"], marker="s",
        linewidth=1.5, markersize=4.5, label=LABELS["fpe"])

# Symmetric-log preserves the large PRNG overhead at small B while
# still showing near-zero overhead at the largest block sizes.
ax.set_yscale("symlog", linthresh=1.0, linscale=0.7, base=10)
ax.set_ylim(-0.2, 1000)
ax.set_yticks([0, 1, 10, 100, 1000])
ax.set_yticklabels(["0%", "+1%", "+10%", "+100%", "+1000%"])
ax.set_xticks(x)
ax.set_xticklabels([str(b) for b in BLOCK_SIZES])
ax.set_xlabel("Block size $B$ (bytes)")
ax.set_ylabel("Runtime overhead vs. SMARM")
ax.grid(axis="y", linestyle="--", linewidth=0.6, alpha=0.45)

boundary_x = BLOCK_SIZES.index(1024) + 0.5
ax.axvline(boundary_x, color="red", linestyle="--", linewidth=1.2)
ax.text(boundary_x + 0.10, 4.0, "FAR < 1.0\n($B$ > 1024)",
        color="red", fontsize=7.5, ha="left", va="center")

ax.legend(loc="upper right", frameon=True, framealpha=0.95,
          edgecolor="#cccccc")
fig.tight_layout(pad=0.3)
fig.savefig(OUT_DIR / "fig_runtime_overhead.pdf", bbox_inches="tight", pad_inches=0.02)
fig.savefig(OUT_DIR / "fig_runtime_overhead.png", dpi=600,
            bbox_inches="tight", pad_inches=0.02)
plt.close(fig)

print("AuthReq CSV:", CSV_PATH)
print("Baseline ms @1000 Hz:", [baseline[b] for b in BLOCK_SIZES])
print("PRNG overhead (%)", [round(v, 2) for v in overhead["prng"]])
print("FPE overhead (%)", [round(v, 2) for v in overhead["fpe"]])
