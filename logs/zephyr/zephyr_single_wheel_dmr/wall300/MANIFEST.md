# Wall300 transfer manifest (Zephyr/TF-M single-task 10 Hz)

Campaign root on the Linux host:

`/home/laoamarin/smarmplus-artifact/logs/zephyr/zephyr_single_wheel_dmr/wall300/`

Repo: `smarmplus-artifact` @ branch `main` (local uncommitted). Do **not** push until reviewed on Windows.

## Intact cells (8/8)

| Cell | raw `.bin` | `.done` | extracted CSV |
|---|---|---|---|
| no-att | `raw/hz10_no-att.bin` | `raw/hz10_no-att.done` | `csv/hz10_no-att_formal_dmr.csv` |
| B=64 | `raw/hz10_original_b64.bin` | `raw/hz10_original_b64.done` | `csv/hz10_original_b64_formal_dmr.csv` |
| B=128 | `raw/hz10_original_b128.bin` | `raw/hz10_original_b128.done` | `csv/hz10_original_b128_formal_dmr.csv` |
| B=256 | `raw/hz10_original_b256.bin` | `raw/hz10_original_b256.done` | `csv/hz10_original_b256_formal_dmr.csv` |
| B=512 | `raw/hz10_original_b512.bin` | `raw/hz10_original_b512.done` | `csv/hz10_original_b512_formal_dmr.csv` |
| B=1024 | `raw/hz10_original_b1024.bin` | `raw/hz10_original_b1024.done` | `csv/hz10_original_b1024_formal_dmr.csv` |
| B=2048 | `raw/hz10_original_b2048.bin` | `raw/hz10_original_b2048.done` | `csv/hz10_original_b2048_formal_dmr.csv` |
| B=4096 | `raw/hz10_original_b4096.bin` | `raw/hz10_original_b4096.done` | `csv/hz10_original_b4096_formal_dmr.csv` |

Summary table: `SUMMARY.md`

## Commit / pull set (gitignore-aware)

**Include (trackable):**

- `logs/zephyr/zephyr_single_wheel_dmr/wall300/SUMMARY.md`
- `logs/zephyr/zephyr_single_wheel_dmr/wall300/PREFLIGHT.md`
- `logs/zephyr/zephyr_single_wheel_dmr/wall300/MANIFEST.md` (this file)
- `logs/zephyr/zephyr_single_wheel_dmr/wall300/csv/*_formal_dmr.csv` (8 files)
- `logs/zephyr/zephyr_single_wheel_dmr/wall300/raw/hz10_*.bin` (8 files)
- `logs/zephyr/zephyr_single_wheel_dmr/wall300/raw/hz10_*.done` (8 files)
- Optional runner logs: `wall300/sweep.log`, `wall300/runner_stdout.log`
- Modified harness/firmware (see below)

**Exclude (already gitignored; local-only):**

- `wall300/artifacts/**` (hex / configs / SHA256SUMS)
- `wall300/builds/**` (empty after sweep)
- `wall300/logs/**` (`*.build.log`, `*.flash*.log`)

## Related source edits in the same repo

| Path | Status | Notes |
|---|---|---|
| `firmware/zephyr-tfm/smarm_experiment/src/mt_dmr_workload.c` | modified | Wheel-only `SMARM_MT_HZ==10` → `wall300` only |
| `logs/zephyr/zephyr_single_wheel_dmr/run_single_wheel.py` | modified | 10 Hz sweep + `--hz` + wall300 output dir |
| `logs/zephyr/zephyr_single_wheel_dmr/sweep.log` | modified | +1 line noise; optional |

Untouched by this campaign: Wheel100/wall30, Wheel1000/wall3, and all concurrent/dual `RT_*` maps.

## Live Zephyr tree (separate git)

Path: `/home/laoamarin/Desktop/master/zephyr/samples/tfm_integration/smarm_experiment/src/mt_dmr_workload.c`  
Branch: `smarmplus-zephyr-mirror` (dirty). Content for the wall300 macros matches the artifact firmware mirror; prefer transferring the **artifact** firmware file for a clean review diff.

## Legacy note

Parent `logs/zephyr/zephyr_single_wheel_dmr/raw/hz10_*.bin` are the older **wall30** 10 Hz cells — do not confuse with `wall300/raw/`.
