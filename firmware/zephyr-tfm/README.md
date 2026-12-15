# Zephyr / TF-M AuthReq SMARM artifact

Secure Memory Attestation (`SMARM` / `SMARM+PRNG` / `SMARM+FPE`) with **AuthReq**
(request-token verification + monotonic challenge counter) over a **256 KiB**
Non-Secure image at `0x08040000`, for **STM32 NUCLEO-L552ZE-Q**.

Contract details: [`ZEPHYR_PORTING_SPEC.md`](ZEPHYR_PORTING_SPEC.md).

## Exact versions

| Component | Version / revision |
|---|---|
| Zephyr | **4.3.0-rc3** (`VERSION` file), research branch `smarmplus-zephyr-mirror`, HEAD `5c58d078c4c` |
| Trusted Firmware-M | west pin **`d3341a660f2f33156e1a8bb8ea47ad83066defea`** |
| MCUboot | west pin `96576b341ee19f1c3af6622256b0d4f3d408e1e3` |
| Zephyr SDK | **0.16.5** |
| Board | `nucleo_l552ze_q/stm32l552xx/ns` |

Shuffle modes (compile-time `ATTEST_SHUFFLE_MODE`):

| Value | Mode name | Algorithm |
|---:|---|---|
| `0` | `original` | SMARM (Fisher–Yates / AES-CTR shuffle of block indices) |
| `1` | `prng` | SMARM+PRNG (AES-CTR PRNG + Lemire + used-bit scan) |
| `2` | `fpe` | SMARM+FPE (FF1-Speck permutation) |

The master key `"MySecureKey123"` in the Secure partition and Non-Secure client is a
**dummy evaluation key only** (not a production secret). Both sides must match.

## Secure `UpdateCounter` order

In `smarm_experiment/smarm_partition/smarm_partition.c`, `attest_update_counter()`
runs immediately after `AuthReq` succeeds and before seed derivation, permutation /
PRNG / FFX initialization, and block HMAC. That matches Algorithms 1–3 and the
FreeRTOS placement in commit `3d7123a` (`UpdateCounter(ctr, chal)` in
`firmware/freertos/Secure/Src/secure_nsc.c`). A failed `AuthReq` leaves
`s_attest_ctr` unchanged. A later DMA-guard or internal abort does not roll it back.

## Layout in this folder

```
firmware/zephyr-tfm/
  smarm_experiment/          # Zephyr NS app + TF-M Application RoT partition
  tfm-patches/               # NS256 flash-layout patches for TF-M (required)
    ns256-layout.patch       # unified diff vs west TF-M pin
    platform/...             # full patched files (same three paths)
  ZEPHYR_PORTING_SPEC.md
  README.md                  # this file
```

## Integrate into a west workspace

1. Create a Zephyr **4.3.0-rc3** west workspace and update modules so TF-M is at
   `d3341a660f2f33156e1a8bb8ea47ad83066defea`.
2. Copy `smarm_experiment/` to:
   `$ZEPHYR_BASE/samples/tfm_integration/smarm_experiment/`
3. Apply the NS256 TF-M patches (from the TF-M module root):

```bash
cd "$ZEPHYR_BASE/../modules/tee/tf-m/trusted-firmware-m"
git apply /path/to/smarmplus-artifact/firmware/zephyr-tfm/tfm-patches/ns256-layout.patch
```

   Or copy the three files under `tfm-patches/platform/...` over the matching paths
   in the TF-M tree. Patched files:

   - `platform/ext/target/stm/nucleo_l552ze_q/partition/flash_layout.h`
   - `platform/ext/target/stm/nucleo_l552ze_q/image_macros_to_preprocess_bl2.c`
   - `platform/ext/target/stm/common/stm32l5xx/bl2/tfm_low_level_security.c`

4. Install Zephyr SDK 0.16.5 and enable the west environment.

## Build and flash (NUCLEO-L552ZE-Q)

From `$ZEPHYR_BASE` (the Zephyr repository root):

```bash
# Default: AuthReq FAR/energy harness, mode=original, B=1024, NormalTask @1000 Hz
west build -b nucleo_l552ze_q/stm32l552xx/ns \
  samples/tfm_integration/smarm_experiment --pristine

west flash -r openocd
```

### Mode / block-size / frequency matrix

```bash
west build -b nucleo_l552ze_q/stm32l552xx/ns -d build-authreq -p always \
  samples/tfm_integration/smarm_experiment -- \
  -DATTEST_NS_256K_REGION=1 \
  -DATTEST_SHUFFLE_MODE=<0|1|2> \
  -DATTEST_BLOCK_SIZE=<64|128|256|512|1024|2048|4096> \
  -DTARGET_FREQ_HZ=<10|100|1000> \
  -DATTEST_DMA_GUARD=1 \
  -DATTEST_AUTH_NEG_TEST=0

west flash -r openocd -d build-authreq
```

### Optional harness selectors

| CMake flag | Effect |
|---|---|
| (default: all off) | AuthReq single-task FAR/energy harness in `src/main.c` |
| `-DATTEST_AUTH_NEG_TEST=1` | Four-case AuthReq negative suite before rounds |
| `-DSMARM_MT1000_ENABLE=1` | Sonar + Wheel + AuthReq formal DMR (rate from `SMARM_MT_HZ`) |
| `-DSMARM_MT_HZ=<10\|100\|1000>` | DMR rate. Default `1000` is Dual wall 1.5 s. `10` is wall 30 s. Concurrent `100` is wall 10 s; wheel-only `100` is wall 30 s |
| `-DSMARM_MT_WHEEL_ONLY=1` | Single-task Speed Sensor (`WheelTask` only; `SonarTask` is not started). Default `0` is concurrent Sonar + Wheel |
| `-DSMARM_MT_NO_ATTEST=1` | `no-att` baseline: sensor tasks only, attest task not started |
| `-DSMARM_FAR_ENABLE=1` | Standalone Gate 2 FAR workload |
| `-DSMARM_RT_WORKLOAD_ENABLE=1` | Gate 3 Sonar/Wheel RT workload |
| `-DSMARM_GATE1_ENABLE=1` | Isolated Gate 1 NS256 runtime harness |

### UART monitor

```bash
minicom -D /dev/ttyACM0 -b 115200
# or:  screen /dev/ttyACM0 115200
```

## Reproduce the AuthReq sweeps

Harnesses live in `../../harnesses/zephyr/`. Finalized raw logs are in
`../../logs/zephyr/`. Set paths before running:

```bash
export ZEPHYR_BASE=/path/to/zephyr          # repo that contains samples/
export ZEPHYR_SDK=/path/to/zephyr-sdk-0.16.5
export HARNESS_ROOT=/path/to/writable/work  # raw/, logs/, builds/ created here
cd /path/to/smarmplus-artifact/harnesses/zephyr
```

### 63-cell single-task FAR (modes × {10,100,1000} Hz × B)

```bash
python3 run_sweep.py
python3 analyze_sweep.py   # reads ../../logs/zephyr/far/raw by default
```

### 3-cell FNB58 energy (B=1024, 1000 Hz, modes 0/1/2)

Requires an FNIRSI FNB58 on USB HID (`2E3C:5558`).

```bash
python3 energy_fnb58/run_energy.py run
python3 energy_fnb58/run_energy.py analyze
```

### 9-cell multi-task 1000 Hz DMR (modes × B ∈ {1024,2048,4096})

```bash
python3 multitask_1000Hz1000Hz/run_mt1000.py
python3 multitask_1000Hz1000Hz/analyze_mt1000.py
```

### Single-task Speed Sensor DMR (`-DSMARM_MT_WHEEL_ONLY=1`)

Table 1 of the revised manuscript. `SonarTask` is not created. `formal_dmr.csv`
keeps the concurrent schema and records `sonar_n=0`. Pair the flag with
`-DSMARM_MT1000_ENABLE=1` and one of:

| Profile | Extra flags | Window |
|---|---|---|
| Wheel10 | `-DSMARM_MT_HZ=10` | 300 s |
| Wheel100 | `-DSMARM_MT_HZ=100` | 30 s |
| Wheel1000 | `-DSMARM_MT_HZ=1000` | 3 s |

`no-att` adds `-DSMARM_MT_NO_ATTEST=1` (the image may still be built at `B=1024`).
SMARM `original` is `-DATTEST_SHUFFLE_MODE=0` with `-DATTEST_BLOCK_SIZE` in
`{1024,2048,4096}`. Leave `-DSMARM_MT_WHEEL_ONLY=0` for Appendix C concurrent
Sonar + Speed builds (10 Hz / wall 30 s, 100 Hz / wall 10 s, 1000 Hz / wall 1.5 s).

```bash
west build -b nucleo_l552ze_q/stm32l552xx/ns -d build-wheel -p always \
  samples/tfm_integration/smarm_experiment -- \
  -DSMARM_MT1000_ENABLE=1 \
  -DSMARM_MT_WHEEL_ONLY=1 \
  -DSMARM_MT_HZ=100 \
  -DSMARM_MT_NO_ATTEST=0 \
  -DATTEST_NS_256K_REGION=1 \
  -DATTEST_SHUFFLE_MODE=0 \
  -DATTEST_BLOCK_SIZE=1024 \
  -DATTEST_DMA_GUARD=1 \
  -DATTEST_AUTH_NEG_TEST=0
```

## Finalized logs packaged with this artifact

| Dataset | Path | Cells |
|---|---|---|
| FAR UART | `logs/zephyr/far/raw/` | 63 |
| FAR summary | `logs/zephyr/far/summary/` | CSV + Markdown |
| Energy UART + FNB58 | `logs/zephyr/energy_fnb58/raw/` | 3 |
| Energy summary | `logs/zephyr/energy_fnb58/` | CSV + Markdown |
| DMR UART | `logs/zephyr/dmr_1000Hz1000Hz/raw/` | 9 |
| DMR summary | `logs/zephyr/dmr_1000Hz1000Hz/` | CSV + Markdown |
| Appendix C Dual 10/100 Hz | `logs/zephyr/zephyr_dmr_gap_fill/` | 20 UART cells + `SUMMARY.md` |
| Table 1 Wheel-only DMR | `logs/zephyr/zephyr_single_wheel_dmr/` | 10 Hz: `wall300/` (8 cells); 100/1000 Hz: `raw/` (8 cells) |
| Table 3 runtime @ 1000 Hz | `logs/zephyr/zephyr_runtime_1000hz/` | 21 cells, \(B=64..4096\), three modes |
| Table 4 energy @ \(B=1024\) | `logs/zephyr/energy_fnb58/` | 3 modes (also summarized in `zephyr_runtime_1000hz/SUMMARY.md`) |

### What those new summaries contain

- **Table 1** (`zephyr_single_wheel_dmr/SUMMARY.md`): Speed Sensor DMR for `no-att` and SMARM `original`, about 3,000 releases per rate (10 Hz / 300 s, 100 Hz / 30 s, 1000 Hz / 3 s). At \(B \le 1024\) every rate is DMR 0. Fixed formal DMR at \(B=2048/4096\): 10 Hz 0.9993 / 0.9997, 100 Hz 0.9993 / 0.9997, 1000 Hz 0.9983 / 0.9993 (`scripts/reproduce_paper_dmr.py`).
- **Table 3** (`zephyr_runtime_1000hz/SUMMARY.md`): end-to-end runtime means (ms) at 1000 Hz. SMARM \(B=64..4096\): 289, 248, 227, 217, 212, 208, 206. SMARM+PRNG: 3236, 985, 412, 264, 224, 211, 207. SMARM+FPE: 3834, 2020, 1113, 660, 433, 319, 261. Std is 0.00 ms on every cell.
- **Table 4** (`energy_fnb58/`, repeated in the runtime summary): gross board energy at \(B=1024\) is 68.805 mJ (SMARM), 72.662 mJ (SMARM+PRNG, +5.61%), 141.989 mJ (SMARM+FPE, +106.36%).
- **Appendix C** (`zephyr_dmr_gap_fill/SUMMARY.md` plus existing `dmr_1000Hz1000Hz/`): concurrent Sonar + Speed at 10 Hz and 100 Hz for `no-att` and all three shuffle modes at \(B \in \{1024,2048,4096\}\). The 1000 Hz block of that summary points at the existing Dual-1000 logs and was not re-run.
