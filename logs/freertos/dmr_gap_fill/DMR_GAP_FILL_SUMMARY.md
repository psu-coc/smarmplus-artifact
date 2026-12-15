# AuthReq FreeRTOS formal DMR gap-fill — review summary

> **Note:** the DMR values below are raw observed-row ratios (missed/eligible). The paper reports the fixed formal DMR over all expected releases in the window (unexecuted releases count as misses); reproduce it with `python3 scripts/reproduce_paper_dmr.py` from the repository root.

**Platform:** NUCLEO-L552ZE-Q, ST-Link VCP **COM3**, AuthReq NS256 (`ATTEST_NS_256K_REGION=1`, `RT_DMR_FORMAL=1`).
**Output root:** `thesis/03_rt_experiment/authreq_256k_sweep/dmr_gap_fill/`
**Captures:** 22/22 OK (no UART faults; formal_dmr.csv present; sources restored).

## Duration note (Sweep 2)

NS RAM is **96 KiB**. Dual Sonar+Wheel formal ledgers for a **30 s** window (~3000×2×16 B) do not fit.
Sweep 2 therefore uses the existing Dual-100 **wall10** profile (~999 eligible/task), matching prior AuthReq Dual-100 runs.
Sweep 1 (single-task Wheel 10 Hz) uses **wall30** as requested (~299 eligible after right-censoring).

### Sweep 1 — Single-task Speed Sensor (Wheel) @ 10 Hz, wall30

| Mode | B | Obs | Eligible | Ontime | Missed | Censored | DMR | OK |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| noattest | - | 30s | 299 | 299 | 0 | 2 | 0.000000 | true |
| original | 64 | 30s | 299 | 299 | 0 | 2 | 0.000000 | true |
| original | 128 | 30s | 299 | 299 | 0 | 2 | 0.000000 | true |
| original | 256 | 30s | 299 | 299 | 0 | 2 | 0.000000 | true |
| original | 512 | 30s | 299 | 299 | 0 | 2 | 0.000000 | true |
| original | 1024 | 30s | 299 | 299 | 0 | 2 | 0.000000 | true |
| original | 2048 | 30s | 164 | 2 | 162 | 0 | 0.987805 | true |
| original | 4096 | 30s | 84 | 1 | 83 | 0 | 0.988095 | true |

### Sweep 2 — Concurrent Sonar + Speed @ 100 Hz, wall10

| Mode | B | Obs | Sonar elig/miss/DMR | Wheel elig/miss/DMR | OK |
|---|---:|---:|---|---|---|
| noattest | - | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| original | 64 | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| original | 128 | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| original | 256 | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| original | 512 | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| original | 1024 | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| original | 2048 | 10s | 544/542/0.996324 | 544/542/0.996324 | yes |
| original | 4096 | 10s | 277/276/0.996390 | 277/276/0.996390 | yes |
| prng | 1024 | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| prng | 2048 | 10s | 548/546/0.996350 | 548/546/0.996350 | yes |
| prng | 4096 | 10s | 281/280/0.996441 | 281/280/0.996441 | yes |
| fpe | 1024 | 10s | 999/0/0.000000 | 999/0/0.000000 | yes |
| fpe | 2048 | 10s | 624/622/0.996795 | 624/622/0.996795 | yes |
| fpe | 4096 | 10s | 344/343/0.997093 | 344/343/0.997093 | yes |

## Paper-oriented takeaway

- **Single-task 10 Hz, wall 30 s (legacy; Table 1 now uses `single_wheel_10Hz_wall300/`):** AuthReq original SMARM → DMR = **0** for all `B ≤ 1024`, and observed ratio **≈0.988** at `B=2048/4096` (same qualitative boundary as 100/1000 Hz).
- **Appendix dual-100 Hz gap:** AuthReq original/PRNG/FPE → DMR = **0** at `B ≤ 1024`, and **≈0.996–0.997** at `B=2048/4096` (both tasks).
- No-attestation baselines: DMR = **0** in both sweeps.

## Artifacts (local only; not pushed)

- UART + meta per cell under `single_wheel_10Hz_wall30/` and `dual_100Hz100Hz_wall10/`
- Machine CSV: `dmr_gap_fill_summary.csv`
- Campaign status: `campaign_run_status_all.csv`

*No `.tex` or GitHub artifact updates were made.*
