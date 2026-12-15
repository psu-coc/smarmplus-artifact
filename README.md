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
| [`scripts/`](scripts/) | Figure generators + `reproduce_paper_dmr.py` (Tables 1/6/7) |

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
│   │   ├── dmr_gap_fill/         # Wheel-10 wall300 + Dual-100 AuthReq DMR
│   │   ├── dmr_Wheel100Hz/       # Table 1 FreeRTOS Wheel 100 Hz formal DMR
│   │   ├── dmr_Wheel1000Hz/      # Table 1 FreeRTOS Wheel 1000 Hz formal DMR
│   │   ├── dmr_10Hz10Hz/         # Tables 6–7 FreeRTOS Dual-10 Hz formal DMR
│   │   ├── dmr_formal_final/     # FINAL_DMR_* summaries + schema notes
│   │   ├── dmr_baseline/         # no-attest Dual-1000 Hz formal_dmr.csv
│   │   └── footprint/            # .map / .su / CSV (no .elf)
│   └── zephyr/
│       ├── far/                  # AuthReq FAR captures (+ progress-ledger.json)
│       ├── energy_fnb58/         # Table 4 gross board energy @ B=1024
│       ├── dmr_1000Hz1000Hz/     # Appendix C Dual-1000 Hz formal DMR
│       ├── zephyr_dmr_gap_fill/  # Appendix C Dual-10 Hz and Dual-100 Hz
│       ├── zephyr_single_wheel_dmr/ # Table 1 Wheel-only (wall300/ for 10 Hz)
│       └── zephyr_runtime_1000hz/   # Table 3 runtime @ 1000 Hz (B=64..4096)
└── scripts/
    ├── requirements.txt
    ├── reproduce_paper_dmr.py    # Tables 1 / 6 / 7 Fixed Formal DMR
    ├── figures/                  # gen_far_*, gen_fig_runtime_*, gen_fig_storage*
    └── analysis/                 # offline summarizers
```

**Observation windows (NS RAM).** Single-task Speed Sensor DMR uses ~3,000
periodic releases at every rate: **10 Hz / 300 s**, **100 Hz / 30 s**, **1000 Hz / 3 s**
(\(N_{\mathrm{jobs}}\approx 2999\) after right-censoring). Concurrent Sonar+Speed dual
logs are shorter because dual 16 B ledgers must fit in **96 KiB** Non-Secure SRAM:
**Dual-10 Hz / 30 s**, **Dual-100 Hz / 10 s**, **Dual-1000 Hz / 1.5 s**.

**Local-only:** inter-start jitter was removed from the revised manuscript. Keep any
legacy jitter captures in a host-side `jitter_local_archive/` outside this clone
(gitignored); do not copy them under `logs/`.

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

### Zephyr/TF-M Secure `UpdateCounter` placement

The TF-M Application RoT partition
(`firmware/zephyr-tfm/smarm_experiment/smarm_partition/smarm_partition.c`) uses the
same order as FreeRTOS commit `3d7123a` and Algorithms 1–3. `attest_update_counter()`
runs immediately after `AuthReq` succeeds and before challenge-seed derivation,
permutation/PRNG/FFX setup, and per-block HMAC. A failed `AuthReq` does not advance
`s_attest_ctr`. A later DMA-guard or internal failure does not roll the counter back.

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

Concurrent Sonar + Speed Sensor DMR (Appendix C) keeps `SMARM_MT_WHEEL_ONLY` at its
default `0`. Single-task Speed Sensor DMR (Table 1) passes `-DSMARM_MT_WHEEL_ONLY=1`,
which does not start `SonarTask`. `SMARM_MT_HZ` selects the rate and observation window.
`SMARM_MT_NO_ATTEST=1` is the `no-att` baseline (attest task not started).

```bash
# Table 1 — Wheel-only, 10 Hz / wall 300 s, SMARM original, B=1024
west build -b nucleo_l552ze_q/stm32l552xx/ns -d build-wheel -p always \
  samples/tfm_integration/smarm_experiment -- \
  -DSMARM_MT1000_ENABLE=1 \
  -DSMARM_MT_WHEEL_ONLY=1 \
  -DSMARM_MT_HZ=10 \
  -DSMARM_MT_NO_ATTEST=0 \
  -DATTEST_NS_256K_REGION=1 \
  -DATTEST_SHUFFLE_MODE=0 \
  -DATTEST_BLOCK_SIZE=1024 \
  -DATTEST_DMA_GUARD=1 \
  -DATTEST_AUTH_NEG_TEST=0

# Appendix C — concurrent Sonar + Wheel, 100 Hz / wall 10 s (WHEEL_ONLY left at 0)
west build -b nucleo_l552ze_q/stm32l552xx/ns -d build-dual -p always \
  samples/tfm_integration/smarm_experiment -- \
  -DSMARM_MT1000_ENABLE=1 \
  -DSMARM_MT_WHEEL_ONLY=0 \
  -DSMARM_MT_HZ=100 \
  -DATTEST_NS_256K_REGION=1 \
  -DATTEST_SHUFFLE_MODE=0 \
  -DATTEST_BLOCK_SIZE=1024 \
  -DATTEST_DMA_GUARD=1
```

Wheel-only (`SMARM_MT_WHEEL_ONLY=1`): `HZ=10` → wall **300 s**, `HZ=100` → wall 30 s,
`HZ=1000` → wall 3 s (~3,000 releases each). Concurrent dual: `HZ=10` → wall 30 s,
`HZ=100` → wall 10 s, `HZ=1000` → wall 1.5 s (96 KiB dual-ledger limit). Defaults
(`SMARM_MT_HZ=1000`, `SMARM_MT_WHEEL_ONLY=0`, `SMARM_MT_NO_ATTEST=0`) reproduce the
existing Dual-1000 Hz cell.

Harnesses: [`harnesses/zephyr/`](harnesses/zephyr/).

## Offline analysis and plots

From the repository root:

```bash
pip install -r scripts/requirements.txt

# Tables 1 / 6 / 7 — Fixed Formal DMR from packaged raw logs (reviewer check)
python scripts/reproduce_paper_dmr.py

# Fig. 8 — FAR panels (far_1000 / far_100 / far_10)
python scripts/figures/gen_far_smarm_figures.py

# Fig. 9 — analytical storage trade-off
python scripts/figures/gen_fig_storage.py

# Fig. 10 — AuthReq runtime overhead vs SMARM
python scripts/figures/gen_fig_runtime_overhead.py
```

Outputs for figure scripts are under `scripts/**/out/` (gitignored).
`reproduce_paper_dmr.py` prints Fixed Formal DMR =
\((N_{\mathrm{jobs}}-N_{\mathrm{ontime}})/N_{\mathrm{jobs}}\) from `formal_dmr.csv`
blocks in `logs/` (Table 1 single-task ~2999 jobs; dual windows as above).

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

The table numbers in this subsection follow the earlier draft still referenced by the
FreeRTOS figure scripts. The revised manuscript numbers for the Zephyr/TF-M datasets
are in [Zephyr/TF-M datasets](#zephyrtf-m-datasets-revised-manuscript) below.

### Tables 2–6 and 8–9

| Paper item | Manuscript label | Firmware / mode | Log / input | Script / notes |
|---|---|---|---|---|
| **Table 1** Speed Sensor DMR | `tab:smarm-dmr` | FreeRTOS + Zephyr single-task Wheel, ~3,000 releases (10 Hz/300 s, 100 Hz/30 s, 1000 Hz/3 s) | FreeRTOS: `dmr_gap_fill/single_wheel_10Hz_wall300/`, `dmr_Wheel100Hz/`, `dmr_Wheel1000Hz/`; Zephyr: `zephyr_single_wheel_dmr/wall300/` + 100/1000 Hz raw | `scripts/reproduce_paper_dmr.py` |
| **Table 2** RT methodology | `tab:rt-methodology` | — | — | Descriptive (FAR / DMR / dual windows) |
| **Table 5** Secure footprint | `tab:footprint` | FreeRTOS AuthReq Secure ELF/MAP, GCC 13.3.1 `-Os` | `logs/freertos/footprint/` (`.map`, `.su`, CSV; no `.elf`) | `harnesses/freertos/authreq_footprint_analyze.py` |
| **Tables 6–7** concurrent DMR | dual Sonar+Speed | FreeRTOS + Zephyr dual (30 s / 10 s / 1.5 s windows) | `logs/freertos/dmr_10Hz10Hz/`, `dmr_gap_fill/dual_100Hz100Hz_wall10/`, `dmr_1000Hz1000Hz/`; Zephyr dual under `zephyr_dmr_gap_fill/` + `dmr_1000Hz1000Hz/` | `scripts/reproduce_paper_dmr.py` |
| **Table 8** energy @ \(B=1024\) | `tab:energy` | FreeRTOS AuthReq, FNB58 + 1000 Hz task | `logs/freertos/energy_fnb58/` | `harnesses/freertos/authreq_energy_summarize.py` |
| **Table 9** related-work comparison | `tab:related` | — | — | Qualitative comparison table (no board log) |

Inter-start jitter is **not** a revised-manuscript table; do not treat
`scripts/analysis/authreq_offline_jitter_rt.py` or host `jitter_local_archive/` as
reviewer deliverables.

Appendix Dual-1000 Hz DMR (FreeRTOS + Zephyr):  
`logs/freertos/dmr_1000Hz1000Hz/` and `logs/zephyr/dmr_1000Hz1000Hz/`  
(`tab:app-multitask-1000`).

### FreeRTOS DMR gap-fill logs

AuthReq Fixed Formal DMR captures that close manuscript Wheel-10 Hz and Dual-100 Hz
cells (no hardware re-run required to inspect these finalized UART trees):

| Workload | Path |
|---|---|
| Single-task Wheel @ 10 Hz, wall **300 s** (Table 1; `RT_PROFILE_WHEEL_10HZ`, REC_CAP 3100) | `logs/freertos/dmr_gap_fill/single_wheel_10Hz_wall300/` |
| Single-task Wheel @ 10 Hz, wall 30 s (legacy; skipped by `reproduce_paper_dmr.py`) | `logs/freertos/dmr_gap_fill/single_wheel_10Hz_wall30/` |
| Concurrent Dual @ 100 Hz / 100 Hz, wall 10 s | `logs/freertos/dmr_gap_fill/dual_100Hz100Hz_wall10/` |
| Campaign summaries | `logs/freertos/dmr_gap_fill/DMR_GAP_FILL_SUMMARY.md`, `dmr_gap_fill_summary.csv`, `campaign_run_status_all.csv` |

`wall300` cells: `noattest` + `original` for \(B\in\{64,128,256,512,1024,2048,4096\}\).
Profile/harness: `firmware/freertos/NonSecure/Inc/rt_experiment_profile.h` (`RT_PROFILE_WHEEL_10HZ`),
`harnesses/freertos/authreq_dmr_gap_fill.ps1`.

Each cell directory mirrors the Dual-1000 layout (`*_uart_capture.txt`,
`*_uart_capture_timestamped.txt`, `*_run_meta.txt`, Secure/NonSecure build logs).

### FreeRTOS formal DMR for Tables 1, 6, and 7

NS256 formal DMR raw trees that back the FreeRTOS numbers in revised Tables 1 / 6 / 7
(Fixed Formal: \((N_{\mathrm{jobs}}-N_{\mathrm{ontime}})/N_{\mathrm{jobs}}\)):

| Manuscript | Workload | Path |
|---|---|---|
| **Table 1** | Single-task Speed Sensor 10 Hz (`Wheel10Hz`, wall 300 s, \(N=2999\)): `no-att` + `original`, \(B\in\{64..4096\}\) | `logs/freertos/dmr_gap_fill/single_wheel_10Hz_wall300/` |
| **Table 1** | Single-task Speed Sensor 100 Hz (`Wheel100Hz`, wall 30 s, \(N=2999\)): `no-att` + `original`, \(B\in\{64..4096\}\) | `logs/freertos/dmr_Wheel100Hz/` |
| **Table 1** | Single-task Speed Sensor 1000 Hz (`Wheel1000Hz`, wall 3 s, \(N=2999\)): `no-att` + `original`, \(B\in\{64..4096\}\) | `logs/freertos/dmr_Wheel1000Hz/` |
| **Tables 6–7** | Concurrent Dual 10 Hz (`dmr_10Hz10Hz*`, wall 30 s, \(N=300\)/task): `no-att`+`original` all \(B\); `prng`/`fpe` at \(B\in\{1024,2048,4096\}\) | `logs/freertos/dmr_10Hz10Hz/` |
| Summaries | `FINAL_DMR_RESULTS.csv`, `FINAL_DMR_TABLES.md`, CSV schema / Fixed Formal notes | `logs/freertos/dmr_formal_final/` (`ARTIFACT_MANIFEST.md`) |

Per-cell files: `*_formal_dmr.csv`, `*_uart_capture.txt`, `run_meta.txt`, `provenance.txt`,
`*_obs_per_second.csv`, `*_dmr_analysis.json` (no jitter). Runs `r1`–`r3` are retained;
publication tables use run 1 when timing hashes match across runs.

## Zephyr/TF-M datasets (revised manuscript)

AuthReq, 256 KiB Non-Secure window at `0x08040000`, DMA guard on. Existing FAR
(`logs/zephyr/far/`) and FNB58 energy (`logs/zephyr/energy_fnb58/`, \(B=1024\)) logs
are unchanged. Packaged here are the UART captures and Markdown/CSV summaries.
West build trees, merged hex images, and `__pycache__` stay local (gitignored).
No hardware re-run is required to read these trees.

| Manuscript item | What it reports | Path |
|---|---|---|
| **Table 1** single-task Speed Sensor DMR | Wheel-only `no-att` and SMARM `original` at 10 Hz (wall **300 s** under `wall300/`), 100 Hz (wall 30 s), and 1000 Hz (wall 3 s); ~3,000 releases; \(B \in \{64..4096\}\) for FreeRTOS parity cells | `logs/zephyr/zephyr_single_wheel_dmr/` (`wall300/` for 10 Hz) |
| **Table 3** end-to-end runtime | SMARM / SMARM+PRNG / SMARM+FPE, \(B = 64..4096\), NormalTask @ 1000 Hz, 10 rounds | `logs/zephyr/zephyr_runtime_1000hz/` |
| **Table 4** gross board energy | Same three modes at \(B=1024\), FNB58, 1000 Hz (raw meter logs unchanged) | `logs/zephyr/energy_fnb58/` (summary also in `zephyr_runtime_1000hz/SUMMARY.md`) |
| **Appendix C** concurrent Sonar + Speed DMR | Dual 10 Hz (wall 30 s) and Dual 100 Hz (wall 10 s), `no-att` plus `original`/`prng`/`fpe` at \(B \in \{1024,2048,4096\}\); Dual 1000 Hz (wall 1.5 s) is the existing log | `logs/zephyr/zephyr_dmr_gap_fill/` and `logs/zephyr/dmr_1000Hz1000Hz/` |

DMR is missed/eligible. Missed = late + incomplete_miss + instr_lost. Censored is not a miss. Wheel-only captures keep the `formal_dmr.csv` schema with `sonar_n=0`.

**Paper DMR vs. the per-capture summaries.** The `SUMMARY.md` tables report the raw
observed-row ratio missed/eligible, whose denominator only counts releases that appear in
the capture. The paper's Tables 1, 6, and 7 instead report the *fixed formal* DMR:
\(N_{\text{jobs}}\) is the number of periodic releases whose deadline (\(D=P\)) falls in the
observation window, and every release that is not `ontime` (late, incomplete, or never
executed because interrupt masking starved SysTick) counts as a miss. Both come from the
same `formal_dmr.csv` rows; regenerate the paper values with

```bash
python3 scripts/reproduce_paper_dmr.py            # prints Tables 1, 6, 7
python3 scripts/reproduce_paper_dmr.py --csv dmr.csv   # every cell, both ratios
```

### Table 1 — Fixed Formal DMR (scripts/reproduce_paper_dmr.py)

Paper Table 1 uses Fixed Formal DMR with \(N_{\mathrm{jobs}}pprox 2999\) at every rate
(10 Hz / wall 300 s under wall300/; 100 Hz / 30 s; 1000 Hz / 3 s). Run
python scripts/reproduce_paper_dmr.py for the authoritative cells. Observed-row
ratios in older SUMMARY.md snippets (wall-30 eligible ≈299) are **not** the paper
table; legacy top-level 
aw/hz10_* wall-30 captures are skipped by the script.

### Table 3 — `logs/zephyr/zephyr_runtime_1000hz/SUMMARY.md`

End-to-end runtime mean (ms) over 10 rounds. Per-round std is 0.00 ms. Raw UART copies of the finalized FAR @1000 Hz cells are under `raw/` (21/21).

| Mode | 64 | 128 | 256 | 512 | 1024 | 2048 | 4096 |
|---|---:|---:|---:|---:|---:|---:|---:|
| original | 289.0 | 248.0 | 227.0 | 217.0 | 212.0 | 208.0 | 206.0 |
| prng | 3236.0 | 985.0 | 412.0 | 264.0 | 224.0 | 211.0 | 207.0 |
| fpe | 3834.0 | 2020.0 | 1113.0 | 660.0 | 433.0 | 319.0 | 261.0 |

### Table 4 — `logs/zephyr/energy_fnb58/`

Gross board energy at \(B=1024\), NormalTask @ 1000 Hz, FNIRSI FNB58. Overhead is relative to SMARM (`original`). These meter logs were already in the repo; the same numbers are repeated in `zephyr_runtime_1000hz/SUMMARY.md`.

| Mode | Runtime mean (ms) | Energy mean (mJ) | Energy min / max (mJ) | Energy overhead | Runtime overhead |
|---|---:|---:|---:|---:|---:|
| original | 212.0 | 68.805 | 68.438 / 69.139 | +0.00% | +0.00% |
| prng | 224.0 | 72.662 | 72.285 / 73.199 | +5.61% | +5.66% |
| fpe | 433.0 | 141.989 | 141.232 / 142.678 | +106.36% | +104.25% |

### Appendix C — concurrent Sonar + Speed

`logs/zephyr/zephyr_dmr_gap_fill/SUMMARY.md` holds the 20 new Dual-10 Hz and Dual-100 Hz cells (one boot each, full programmed wall, `formal_dmr.csv` row counts match `sonar_n` and `wheel_n`). `no-att` is a \(B=1024\) image with the attest task not started. Dual-1000 Hz rows in that summary are copied from the existing `logs/zephyr/dmr_1000Hz1000Hz/` captures and were not re-run.

10 Hz, wall 30 s (Speed DMR matches Sonar on every cell):

| Mode | \(B\) | Eligible | Ontime | Missed | Censored | DMR |
|---|---:|---:|---:|---:|---:|---:|
| no-att | — | 299 | 299 | 0 | 2 | 0.0000 |
| original | 1024 | 299 | 299 | 0 | 2 | 0.0000 |
| original | 2048 | 192 | 2 | 190 | 0 | 0.9896 |
| original | 4096 | 99 | 1 | 98 | 0 | 0.9899 |
| prng | 1024 | 299 | 299 | 0 | 2 | 0.0000 |
| prng | 2048 | 194 | 2 | 192 | 0 | 0.9897 |
| prng | 4096 | 99 | 1 | 98 | 0 | 0.9899 |
| fpe | 1024 | 299 | 299 | 0 | 2 | 0.0000 |
| fpe | 2048 | 230 | 4 | 226 | 0 | 0.9826 |
| fpe | 4096 | 141 | 1 | 140 | 0 | 0.9929 |

100 Hz, wall 10 s (Sonar and Speed agree except FPE \(B=4096\), where Speed eligible/missed are 465/464 and Speed DMR is 0.9978):

| Mode | \(B\) | Sonar eligible | Sonar DMR | Speed eligible | Speed DMR |
|---|---:|---:|---:|---:|---:|
| no-att | — | 999 | 0.0000 | 999 | 0.0000 |
| original | 1024 | 999 | 0.0000 | 999 | 0.0000 |
| original | 2048 | 634 | 0.9968 | 634 | 0.9968 |
| original | 4096 | 327 | 0.9969 | 327 | 0.9969 |
| prng | 1024 | 999 | 0.0000 | 999 | 0.0000 |
| prng | 2048 | 644 | 0.9969 | 644 | 0.9969 |
| prng | 4096 | 329 | 0.9970 | 329 | 0.9970 |
| fpe | 1024 | 999 | 0.0000 | 999 | 0.0000 |
| fpe | 2048 | 764 | 0.9948 | 764 | 0.9948 |
| fpe | 4096 | 464 | 0.9978 | 465 | 0.9978 |

1000 Hz, wall 1.5 s, from `logs/zephyr/dmr_1000Hz1000Hz/` (not re-run):

| Mode | \(B\) | Sonar DMR | Speed DMR |
|---|---:|---:|---:|
| original | 1024 | 0.0000 | 0.0000 |
| original | 2048 | 0.9962 | 0.9953 |
| original | 4096 | 0.9959 | 0.9938 |
| prng | 1024 | 0.0000 | 0.0000 |
| prng | 2048 | 0.9979 | 0.9969 |
| prng | 4096 | 0.9981 | 0.9962 |
| fpe | 1024 | 0.0000 | 0.0000 |
| fpe | 2048 | 0.9991 | 0.9982 |
| fpe | 4096 | 0.9986 | 0.9972 |

## License / citation

Use this package together with the IEEE Access manuscript. When citing experimental
numbers, name the `(OS, shuffle mode, B)` cell and the corresponding path under `logs/`.
