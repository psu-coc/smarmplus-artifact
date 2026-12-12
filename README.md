# SMARM+ artifact (IEEE Access)

Public reproduction package for
**SMARM+: Analyzing and Enhancing Shuffled Measurements for Remote Attestation in Real-Time IoT Settings**.

This repository contains **AuthReq** firmware, host harnesses, finalized measurement logs,
and the scripts that regenerate the paper’s quantitative figures and tables for
**FreeRTOS** (bare-metal Secure) and **Zephyr/TF-M**.

Board: **STM32 NUCLEO-L552ZE-Q** · attested Non-Secure window **256 KiB @ `0x08040000`**.

| Path | Contents |
|---|---|
| [`firmware/freertos/`](firmware/freertos/) | Bare-metal Secure + FreeRTOS Non-Secure (SMARM / +PRNG / +FPE + AuthReq) |
| [`firmware/zephyr-tfm/`](firmware/zephyr-tfm/) | TF-M Application RoT partition + Zephyr NS app, NS256 patches, porting spec |
| [`harnesses/freertos/`](harnesses/freertos/) | PowerShell/Python AuthReq FAR, DMR, energy, footprint campaigns |
| [`harnesses/zephyr/`](harnesses/zephyr/) | Zephyr FAR sweep, FNB58 energy, Dual-1000 Hz DMR capture/analyze |
| [`logs/freertos/`](logs/freertos/) | Finalized FreeRTOS AuthReq raw/summary logs |
| [`logs/zephyr/`](logs/zephyr/) | Finalized Zephyr AuthReq raw/summary logs |
| [`scripts/`](scripts/) | Figure generators + offline table/jitter analysis |

## Directory layout

```
smarmplus-artifact/
├── README.md
├── .gitignore
├── firmware/
│   ├── freertos/                 # Secure + NonSecure + Drivers/Middlewares + CubeIDE
│   └── zephyr-tfm/               # smarm_experiment + tfm-patches + ZEPHYR_PORTING_SPEC.md
├── harnesses/
│   ├── freertos/                 # authreq_step*.ps1 / authreq_*.py
│   └── zephyr/                   # run_sweep.py, capture_uart.py, energy/DMR helpers
├── logs/
│   ├── freertos/
│   │   ├── far/{raw,summary}/
│   │   ├── far_continuous/       # FreeRTOS FAR rounds used for Fig. 8
│   │   ├── energy_fnb58/
│   │   ├── dmr_1000Hz1000Hz/     # Dual-1000 Hz formal_dmr UART captures
│   │   ├── dmr_gap_fill/         # Wheel-10 Hz + Dual-100 Hz AuthReq DMR gap-fill
│   │   ├── dmr_baseline/         # no-attest Dual-1000 Hz formal_dmr.csv
│   │   ├── footprint/            # .map / .su / CSV (no .elf)
│   │   └── analysis/             # offline jitter/RT summary CSV
│   └── zephyr/
│       ├── far/                  # AuthReq FAR captures (+ progress-ledger.json)
│       ├── energy_fnb58/
│       └── dmr_1000Hz1000Hz/
└── scripts/
    ├── requirements.txt
    ├── figures/                  # gen_far_*, gen_fig_runtime_*, gen_fig_storage*
    └── analysis/                 # authreq_offline_jitter_rt.py, summarizers
```

**Local-only (not in this repo):** host-side `jitter_local_archive/` captures remain
outside the artifact and must not be copied under `logs/`.

## Hardware and toolchain

| Item | Requirement |
|---|---|
| Board | STM32 **NUCLEO-L552ZE-Q** (TrustZone-M) |
| FreeRTOS toolchain | STM32CubeIDE / **GCC 13.3.1**, optimization **`-Os`** |
| Zephyr | **4.3.0-rc3**, SDK **0.16.5** |
| TF-M | west pin `d3341a660f2f33156e1a8bb8ea47ad83066defea` (see Zephyr README) |
| Host Python | 3.10+ with `matplotlib`, `numpy` (`pip install -r scripts/requirements.txt`) |
| Energy meter | FNIRSI **FNB58** on the board 5 V USB supply (gross board energy) |
| UART | ST-LINK VCP **115200 8N1** |

**Dummy evaluation key:** both FreeRTOS and Zephyr images use `"MySecureKey123"` as the
shared master key. This is **not** a production secret; Secure and Non-Secure sides must match.

Shuffle modes (`ATTEST_SHUFFLE_MODE`): `0` = SMARM (original), `1` = SMARM+PRNG, `2` = SMARM+FPE.

### FreeRTOS Secure `UpdateCounter` placement

In `firmware/freertos/Secure/Src/secure_nsc.c`, after `AuthReq` succeeds the Secure
world advances the monotonic counter via `UpdateCounter(ctr, chal)` **before**
seed/permutation/PRNG/FFX initialization and block hashing, matching Algorithms 1–3
in the revised manuscript. A failed `AuthReq` leaves the counter unchanged.

## Build and flash

### FreeRTOS

See [`firmware/freertos/README.md`](firmware/freertos/README.md).

1. Open the CubeIDE projects under `firmware/freertos/STM32CubeIDE/`.
2. Select `(mode, B)` macros / configs for the desired cell (`ATTEST_NS_256K_REGION=1`).
3. Build Secure then NonSecure (`-Os`), flash Secure then NonSecure, open UART, reset.

Host campaigns (examples from repo root on Windows PowerShell):

```powershell
# FAR / runtime matrix (AuthReq)
.\harnesses\freertos\authreq_step3_sweep.ps1

# Dual-1000 Hz DMR
.\harnesses\freertos\authreq_step_multitask_1000.ps1

# Energy at B=1024 (FNB58 + UART markers)
.\harnesses\freertos\authreq_step_energy_b1024.ps1
```

Paths inside those scripts may still assume a local checkout layout; prefer running
them from a workspace that mirrors this artifact, or set the log output directory
to `logs/freertos/...`.

### Zephyr / TF-M

See [`firmware/zephyr-tfm/README.md`](firmware/zephyr-tfm/README.md) and
[`firmware/zephyr-tfm/ZEPHYR_PORTING_SPEC.md`](firmware/zephyr-tfm/ZEPHYR_PORTING_SPEC.md).

```bash
# After integrating smarm_experiment + TF-M NS256 patches into a Zephyr west workspace:
west build -b nucleo_l552ze_q/stm32l552xx/ns \
  samples/tfm_integration/smarm_experiment --pristine
west flash -r openocd
```

Harnesses: [`harnesses/zephyr/`](harnesses/zephyr/).

## Offline analysis and plots

From the repository root:

```bash
pip install -r scripts/requirements.txt

# Fig. 8 — FAR panels (far_1000 / far_100 / far_10)
python scripts/figures/gen_far_smarm_figures.py

# Fig. 9 — analytical storage trade-off
python scripts/figures/gen_fig_storage.py

# Fig. 10 — AuthReq runtime overhead vs SMARM
python scripts/figures/gen_fig_runtime_overhead.py

# Table 3 / jitter numbers (Dual-1000 Hz AuthReq)
python scripts/analysis/authreq_offline_jitter_rt.py
```

Outputs are written under `scripts/**/out/` (gitignored). Finalized paper CSVs also
remain under `logs/freertos/analysis/` and `logs/*/.../summary/`.

## Artifact-to-paper mapping

Manuscript labels are given in parentheses. Figure/table numbers follow the IEEE Access
ordering of the evaluation figures/tables in the current draft (conceptual early figures
are omitted here).

### Figures 7–10

| Paper item | Manuscript label | Firmware / mode | Log / input | Script |
|---|---|---|---|---|
| **Fig. 7** \(t_{\mathrm{disabled}}\) | `fig:tdisabled_nucleo` | FreeRTOS + Zephyr/TF-M Secure builds, AuthReq HMAC IRQ-off | Platform \(t_{\mathrm{disabled}}\) series used for `tdisabledplot.pdf` | plotting asset in paper tree (`tdisabledplot.pdf`); rebuild from per-block cycle logs in FAR UART banners |
| **Fig. 8** FAR (10/100/1000 Hz) | `fig:setup_and_baseline_far` | SMARM `original`, FreeRTOS + Zephyr/TF-M | `logs/freertos/far_continuous/far_rounds_continuous.csv`; `logs/zephyr/far/progress-ledger.json` | `scripts/figures/gen_far_smarm_figures.py` → `far_10.pdf`, `far_100.pdf`, `far_1000.pdf` |
| **Fig. 9** storage trade-off | `fig:storage_tradeoff` | Analytical (\|M\|=256 KiB) | none (closed form) | `scripts/figures/gen_fig_storage.py` → `fig_storage.pdf` |
| **Fig. 10** runtime overhead | `fig:runtime_overhead` | FreeRTOS AuthReq `original`/`prng`/`fpe`, 1000 Hz | `logs/freertos/far/summary/authreq_256k_sweep_summary.csv` | `scripts/figures/gen_fig_runtime_overhead.py` → `fig_runtime_overhead.pdf` |

### Tables 2–6 and 8–9

| Paper item | Manuscript label | Firmware / mode | Log / input | Script / notes |
|---|---|---|---|---|
| **Table 2** RT methodology | `tab:rt-methodology` | — | — | Descriptive (FAR / DMR / jitter workloads) |
| **Table 3** Speed Sensor DMR | `tab:smarm-dmr` | FreeRTOS SMARM AuthReq, Speed Sensor 100/1000 Hz | Single-task DMR campaign results summarized in paper; Dual AuthReq captures under `logs/freertos/dmr_*`; Wheel-10 / Dual-100 gap-fill under `logs/freertos/dmr_gap_fill/` | Formal DMR from embedded `formal_dmr.csv` in UART |
| **Table 4** inter-start jitter | `tab:smarm-jitter` | FreeRTOS Dual-1000 Hz AuthReq (`original`/`prng`/`fpe`) | `logs/freertos/dmr_1000Hz1000Hz/**/uart_capture.txt`; baseline `logs/freertos/dmr_baseline/*.csv` (host `jitter_local_archive/` is local-only, not shipped) | `scripts/analysis/authreq_offline_jitter_rt.py` |
| **Table 5** Secure footprint | `tab:footprint` | FreeRTOS AuthReq Secure ELF/MAP, GCC 13.3.1 `-Os` | `logs/freertos/footprint/` (`.map`, `.su`, CSV; no `.elf`) | `harnesses/freertos/authreq_footprint_analyze.py` / `scripts/analysis/authreq_footprint_analyze.py` |
| **Table 6** end-to-end runtime | `tab:runtime_overhead` | FreeRTOS AuthReq all modes × \(B\) @ 1000 Hz | `logs/freertos/far/summary/authreq_256k_sweep_summary.csv` (+ raw under `logs/freertos/far/raw/`) | `harnesses/freertos/authreq_analyze_sweep.ps1` |
| **Table 8** energy @ \(B=1024\) | `tab:energy` | FreeRTOS AuthReq, FNB58 + 1000 Hz task | `logs/freertos/energy_fnb58/` | `harnesses/freertos/authreq_energy_summarize.py` |
| **Table 9** related-work comparison | `tab:related` | — | — | Qualitative comparison table (no board log) |

Appendix Dual-1000 Hz DMR (FreeRTOS + Zephyr):  
`logs/freertos/dmr_1000Hz1000Hz/` and `logs/zephyr/dmr_1000Hz1000Hz/`  
(`tab:app-multitask-1000`).

### FreeRTOS DMR gap-fill logs

AuthReq Fixed Formal DMR captures that close manuscript Wheel-10 Hz and Dual-100 Hz
cells (no hardware re-run required to inspect these finalized UART trees):

| Workload | Path |
|---|---|
| Single-task Wheel @ 10 Hz, wall 30 s | `logs/freertos/dmr_gap_fill/single_wheel_10Hz_wall30/` |
| Concurrent Dual @ 100 Hz / 100 Hz, wall 10 s | `logs/freertos/dmr_gap_fill/dual_100Hz100Hz_wall10/` |
| Campaign summaries | `logs/freertos/dmr_gap_fill/DMR_GAP_FILL_SUMMARY.md`, `dmr_gap_fill_summary.csv`, `campaign_run_status_all.csv` |

Each cell directory mirrors the Dual-1000 layout (`*_uart_capture.txt`,
`*_uart_capture_timestamped.txt`, `*_run_meta.txt`, Secure/NonSecure build logs).

## License / citation

Use this package together with the IEEE Access manuscript. When citing experimental
numbers, name the `(OS, shuffle mode, B)` cell and the corresponding path under `logs/`.
