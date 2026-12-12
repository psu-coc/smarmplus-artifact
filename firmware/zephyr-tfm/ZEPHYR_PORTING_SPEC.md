# Zephyr / TF-M porting spec: AuthReq + 256 KiB SMARM / SMARM+PRNG / SMARM+FPE

Source of truth is branch `feat/smarm-auth-req` in this FreeRTOS tree.

| Commit | Role |
|---|---|
| `6380be7` | Firmware. AuthReq, constant-time PRNG scan, DMA guard, 256 KiB window. |
| `a3ec0eb` | 63-config single-task sweep, floor-clamped FAR, footprint, FNB58 energy, one 100 Hz multi-task run. |
| `d1c9002` | `1000Hz1000Hz` Sonar+Wheel matrix (3 modes × B = 1024, 2048, 4096) and Mode 0 restore boot log. |

Port the Secure measurement from `6380be7`. Do not re-derive the protocol from the paper tables. Those tables are pre-AuthReq. Later commits on this branch only add logs and scripts.

Board: STM32 NUCLEO-L552ZE-Q, Cortex-M33, SYSCLK 110 MHz, TrustZone-M. UART is ST-LINK VCP, 115200 8N1. Secure compiler flag used for every measured ELF: `-Os` (`-mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard`). Secure code is also built with `-mcmse`. Do not switch the attestation objects to `-O2` or `-O0`.

On Zephyr, the Non-Secure side is the Zephyr application and the Secure side is a TF-M partition. Replace the NSC call with PSA IPC, but keep the request bytes, the Secure algorithm, the IRQ-off window, and the UART strings below. Host scripts match those strings, not the transport.

## 1. Build flags

Header: `Secure_nsclib/attest_overhead_cfg.h`.

| Flag | Campaign value | Meaning |
|---|---|---|
| `ATTEST_NS_256K_REGION` | `1` | Attest `0x08040000`–`0x0807FFFF` (256 KiB). `ATTEST_DATA_BASE=0x08040000`, `TOTAL_SIZE=0x40000`. |
| `ATTEST_TABLE_I_REGION` | `0` | Must stay off. That switch is the historical 512 KiB window at `0x08000000`. |
| `ATTEST_SHUFFLE_MODE` | `0`, `1`, or `2` | `0` original SMARM, `1` SMARM+PRNG, `2` SMARM+FPE. Names printed as `original`, `prng`, `fpe`. |
| `ATTEST_BLOCK_SIZE` | `64, 128, 256, 512, 1024, 2048, 4096` | Bytes. `BLOCKS = 0x40000 / B`. Must be a multiple of 32. |
| `ATTEST_DMA_GUARD` | `1` | Fail-closed. Any DMA1/DMA2 channel `CCR.EN` aborts the round. |
| `ATTEST_DMA_GUARD_TEST` | `0` | Validation probe only. |
| `ATTEST_AUTH_NEG_TEST` | `0` for every benchmark; `1` for the one negative-test image | See section 6. |
| `ATTEST_IRQ_HMAC_MASK` | `1` | Interrupts masked around each block HMAC update. |
| `USE_SAU_APPROACH` | `0` | Do not port SMARM-Guard into this matrix. |
| `USE_SNAP` | `0` | Do not port SMARM-Snap into this matrix. |
| `FAR_REF_NO_IRQ_DISABLE` | `0` | IRQ-on HMAC is not this campaign. |
| `ATTEST_PASSES` | `1` | One shuffled traversal per round. |
| `ATTEST_REENTRANCY_TEST` | `0` | |
| `TARGET_FREQ_HZ` | `10`, `100`, or `1000` | Dummy periodic task for the 63-config FAR sweep. In `NonSecure/Src/main.c`. |

Single-task sweep also keeps `PULSE_SMOKE_TEST=0`, `PHASE3_WITH_ORIGINAL_SMARM=0`, `RT_DMR_FORMAL=0`, and `TABLE_I_RUNTIME=0`. The 63-config logs are the dummy `NormalTask` path, not the Table I “no NormalTask” path.

## 2. Secure algorithm

Implement these files’ behavior. Line numbers are `Secure/Src/secure_nsc.c` on `6380be7` (unchanged by the two experiment commits).

| Piece | Path |
|---|---|
| Region, passes, block count | `secure_nsc.c` lines 30–56 |
| Master key and HMAC context | `secure_nsc.c` `key[] = "MySecureKey123"`, global `hmac` |
| DMA enable scan and abort | `attest_dma_any_channel_enabled`, `attest_dma_guard_abort` (lines 316–337) |
| KDF + AuthReq + counter | lines 399–481 |
| AES-CTR PRNG and Lemire sampler | `prng_init` through `prng_uniform_u32` (lines 498–555) |
| Fisher–Yates (mode 0 only) | `shuffle_secure_aes_ctr` |
| Constant-time bitmap scan (mode 1) | `rtsmarm_find_kth_zero` (lines 577–631). `noinline`. Always walks `i = 0 .. n-1`. No early `break`. |
| FF1-Speck (mode 2) | `FF1_SetKey_Speck` / `FF1Permute_Speck` in `STM32CubeIDE/Secure/Application/User/Speck/ff1_speck.c` |
| NSC body: AuthReq, three modes, DMA check, IRQ-off HMAC, counter update | `SECURE_ShuffledHMAC_secure` (lines 637–1012) |
| Request and return codes | `Secure_nsclib/secure_nsc.h` |
| Non-Secure token builder and UART | `NonSecure/Src/main.c` `ns_attest_*` and `SMARM_Experiment_Task` |

### 2.1 Keys and AuthReq

At Secure boot, once, call `SECURE_Attest_Init`. Do not call it again from the attestation entry. A second call would reset the counter and accept a replay.

```
KDF(label, k) = HMAC-SHA256(k, label) with a one-byte label
k_prp = KDF(0x00, k)   /* order / AES-CTR / FFX */
k_mac = KDF(0x01, k)   /* evidence HMAC */
k_req = KDF(0x02, k)   /* request token */
```

`k` is the ASCII string `MySecureKey123` with no extra NUL in the HMAC length (`strlen`). This is a **dummy evaluation key only** (not a production secret); Secure and Non-Secure must use the same string so AuthReq tokens verify in lab runs. Store `s_k_prp`, `s_k_mac`, `s_k_req` (32 bytes each), `s_attest_ctr` (`uint64_t`, starts at 0), and `s_attest_keys_ready`.

Request from Non-Secure:

```
typedef struct {
  uint64_t chal;
  uint8_t  token[32];
} SECURE_AttestRequest_t;
```

`chal` is serialized big-endian into 8 bytes. The token is `HMAC-SHA256(k_req, chal_be)`. The Non-Secure harness builds that token **before** `Attest_Start` and **before** the runtime timer starts. TF-M must do the same: token generation is outside the measured window and outside the FNB58 `Attest_Start`/`Attest_End` window.

AuthReq, before any shuffle or evidence HMAC:

1. If keys were not initialized, return `ATTEST_ERR_INTERNAL` (-3). Do not derive keys here.
2. If `chal <= s_attest_ctr`, fail.
3. Else compute `HMAC-SHA256(k_req, chal_be)` and compare all 32 bytes with `token` by OR of XOR (no early exit).
4. On failure: zero the digest, set `report->sau_config_avg_cycles = 0xBAD00007`, return `ATTEST_ERR_AUTH` (-7). Do **not** change `s_attest_ctr`.
5. On success, immediately call `UpdateCounter` (`s_attest_ctr = chal`) before seed, permutation, PRNG, or FFX initialization and before block hashing (Algorithms 1–3). A later DMA or internal failure does not roll the counter back.

Return codes also used by the UART mapper:

| Code | Value | UART tag |
|---|---|---|
| `ATTEST_OK` | 0 | no error line |
| `ATTEST_ERR_CMSE_DIGEST` | -1 | `CMSE_FAIL(digest ptr)`, code `0xBAD00001` |
| `ATTEST_ERR_CMSE_REQ` | -2 | `CMSE_FAIL(req ptr)`, code `0xBAD00002` |
| `ATTEST_ERR_INTERNAL` | -3 | `ATTEST_ERR` |
| `ATTEST_ERR_DMA` | -4 | `DMA_GUARD_ABORT`, code `0xBAD00004` |
| `ATTEST_ERR_REENT` | -5 | `ATTEST_ERR` |
| `ATTEST_ERR_AUTH` | -7 | `AUTH_FAIL(AuthReq)`, code `0xBAD00007` |

On Zephyr, CMSE pointer checks become a check that the inbound buffer is a Non-Secure / application buffer. Keep the same return codes and UART tags so the host scripts still fire.

### 2.2 Evidence measurement

After AuthReq succeeds:

1. Seed: `HMAC-SHA256(k_prp, chal_be)` → 16-byte AES key + 16-byte IV.
2. Evidence HMAC starts with `HMAC init(k_mac)` then `HMAC update(chal_be, 8)`. That 8-byte update is inside the round, outside the per-block IRQ-off window.
3. For each block, select the index with the active shuffle mode, then:
   - Disable IRQ.
   - `DMA_GUARD`: if any DMA1/DMA2 channel enable bit is set, re-enable IRQ, zero digest and HMAC state, return `ATTEST_ERR_DMA`. Do not disable or enable DMA. Fail closed.
   - `HMAC update` of that block.
   - Read `DWT->CYCCNT` (or the TF-M equivalent cycle counter) across that IRQ-off window only.
   - Enable IRQ.
4. Finalize HMAC, copy the 32-byte digest out, and wipe the HMAC context. `UpdateCounter` already ran immediately after AuthReq succeeded.

`t_disabled` is the mean and max of those per-block IRQ-off cycle spans. Convert with `µs = cycles / 110` at 110 MHz. Do not include AuthReq, order generation, or token generation in `t_disabled`.

### 2.3 Shuffle modes

Mode 0. Fill `indices[i] = i`, then AES-CTR Fisher–Yates using `prng_uniform_u32` (Lemire multiply-high, `noinline`, rejection only for modulo bias). HMAC walks `indices[i]`.

Mode 1. `n`-bit bitmap, cleared each pass. For block `i`, `remaining = n - i`, draw `k` uniform in `[0, remaining)`, then `rtsmarm_find_kth_zero(n, k)`. The scan always visits every index. The match is arithmetic plus the `orr` / `lsrs` / `eor` sequence. Do not restore an early-exit scan: that is the pre-`89a31ef` code and it is about 1.5× faster at `B=64`. Set the chosen bit. IRQ-off HMAC is only the block update, not the scan.

Mode 2. `FF1_SetKey_Speck` from the 16-byte seed. Tweak is the low 32 bits of `chal`, XOR the pass index (pass is 0 when `ATTEST_PASSES=1`). Index is `FF1Permute_Speck(i, n, key, tweak)`. Reject `idx >= n` with `ATTEST_ERR_INTERNAL` and code `0xBAD00003`.

Order generation for modes 1 and 2 runs with interrupts enabled. That is why PRNG/FPE runtime grows at small `B` while `t_disabled` stays almost the same across modes.

## 3. UART contract

115200 8N1. Host capture stops the single-task sweep on a line matching `^FAR mean=`. Energy capture keys off `Attest_Start` / `Attest_End`. A leading `.` is the NormalTask heartbeat (`NonSecure/Src/main.c` around the periodic task). It is not an error. Scripts accept `Attest_*` with that prefix.

A successful round prints, in order:

```
Attest_Start round=N
Attest_End round=N
Round N: Runtime=<ms> ms, NS=<actual>/<expected> activations, FAR=<int>.<4 digits>
t_disabled avg=<cycles> cy (<int>.<3 digits> us), max=<cycles> cy (<int>.<3 digits> us)
```

`N` is 1-based. `Runtime` is integer milliseconds:

```
runtime_ms = tim2_diff * 1000 / 137500
```

TIM2 on this board is 137.5 kHz. If Zephyr uses a different timer, print the same integer millisecond field. `expected = runtime_ms * TARGET_FREQ_HZ / 1000` using integer division. Printed FAR is `actual/expected` rounded to 4 decimals and **may exceed 1**. Host post-processing does not trust that printed FAR for the paper table.

After 10 rounds:

```
=== SUMMARY SMARM Baseline FAR @<Hz> Hz shuffle=<original|prng|fpe> B=<B> (10 rounds) ===
Mean: <ms> ms
Min:  <ms> ms
Max:  <ms> ms
FAR mean=<int>.<4 digits>, min=<int>.<4 digits>, max=<int>.<4 digits>
t_disabled: DWT over each IRQ-off window (110 MHz).
```

Banner that must appear for a 256 KiB FAR/energy image:

```
SMARM FAR/Energy shuffle=<name> B=<B> |M|=256KiB @0x08040000, 1 pass/round, NormalTask @<Hz> Hz, HMAC IRQ-off (10 rounds).
```

Error lines, only on failure (absence means `ATTEST_OK`):

```
SAU_config_avg_cycles=AUTH_FAIL(AuthReq)
SAU_config_avg_cycles=DMA_GUARD_ABORT
SAU_config_avg_cycles=CMSE_FAIL(req ptr)
SAU_config_avg_cycles=CMSE_FAIL(digest ptr)
SAU_config_avg_cycles=ATTEST_ERR(rc=<rc>,code=0x<8 hex>)
```

The host greps `AUTH_FAIL`, `DMA_GUARD_ABORT`, `CMSE_FAIL`, and `ATTEST_ERR`. A clean campaign has zero hits.

### 3.1 `far_floor_clamped`

Script: `thesis/03_rt_experiment/scripts/authreq_analyze_sweep.ps1`.

```
expected_float = runtime_ms * freq_hz / 1000
expected_floor = floor(expected_float)     /* matches the firmware integer expected */
far_floor_clamped = min(1, actual / expected_floor)
```

If `expected_floor` is 0, the obligation is empty: record `far_floor_clamped = 1` and do not divide. `far_pooled = min(1, sum(actual) / sum(expected_float))` is a biased cross-check. Report the floor-clamped mean. The fractional clamp `min(1, actual/expected_float)` is the superseded column.

### 3.2 FNB58 markers

`Attest_Start` is transmitted **before** the timer start. `Attest_End` is transmitted **after** the timer stop. Energy is the integral of `V*I` between those UART arrival times. Do not subtract idle. Meter is FNIRSI FNB58, HID `2E3C:5558`, about 100 samples/s. Scripts:

- `thesis/03_rt_experiment/energy_fnb58/scripts/fnb58_sync_capture.py`
- `thesis/03_rt_experiment/scripts/authreq_energy_summarize.py`
- `thesis/03_rt_experiment/scripts/authreq_step_energy_b1024.ps1`

Reference result at `B=1024`, 10 rounds, dummy task 1000 Hz (`a3ec0eb`): SMARM 249 ms / 90.463 mJ, PRNG 261.5 ms / 95.629 mJ, FPE 354 ms / 134.486 mJ. Mean power was about 373–375 mW. That current included whatever was still attached to the board; do not describe it as sensor-off unless the Zephyr setup measures a lower idle.

### 3.3 Multi-task UART

Profile `RT_PROFILE_1000HZ_1000HZ` in `NonSecure/Inc/rt_experiment_profile.h`: Sonar and Wheel, period 1 ms, observation 1.5 s, nominal 1500 jobs, record cap 1600, `run=wall15`. Build flags: `PULSE_SMOKE_TEST=1` on the `#else` branch, `PHASE3_WITH_ORIGINAL_SMARM=1`, `RT_DMR_FORMAL=1`, `RT_SENSOR_PROFILE=RT_PROFILE_1000HZ_1000HZ`. `RT_DUAL_HIGH_RATE` stays 0 inside that profile. Sonar is a trigger stub, not an echo measurement.

Stop capture on `PHASE3 DMR done`. The dump line the summary parser uses:

```
profile=1000Hz1000Hz run=wall15 shuffle_mode=<name> B=<B> ... attest_rounds=<n> rounds_at_stop=<n> rounds_boundary=<n> incomplete=0 tdis_avg=<cycles> tdis_max=<cycles> last_round_ms=<ms>
attest_rounds_in_obs=<n>
```

Then `BEGIN formal_dmr.csv` / `END formal_dmr.csv` with header:

```
task,job_id,iter_ord,sched_wake_tick,r_us,d_us,s_us,f_us,window_open_us,status,status_code,flags,T0_us,Tend_us,tick0,tick0_tim2_us,period_us,D_equals_P
```

Latency is `f_us - r_us` on `status=ontime` only. Missed is `late` + `incomplete_miss` + `instr_lost`. `censored` is not a miss. The dump currently prints `|M|=0x20000` from a hardcoded constant. The image under test is still the 256 KiB region. Zephyr should print `|M|=0x40000` if it prints a size at all.

`100Hz100Hz` (already captured once, Mode 0, `B=1024`, in `a3ec0eb`) is wall 10 s, 10 ms period, cap 1100. It is not part of the 9-cell matrix.

## 4. Experiment matrix

Run every cell on the 256 KiB window with `ATTEST_DMA_GUARD=1`, `ATTEST_AUTH_NEG_TEST=0` except the one negative test, and `-Os`. Reject a cell on any error tag, `SecureFault`, or `HardFault`.

### 4.1 Negative test (one image)

`ATTEST_AUTH_NEG_TEST=1`, mode 0, `B=1024`, 256 KiB. Expected line:

```
AUTH_NEG_TEST pass=1 bad_tok=1(rc=-7) same_chal_ok=1(rc=0) replay_eq=1(rc=-7) replay_lt=1(rc=-7)
```

Then restore `ATTEST_AUTH_NEG_TEST=0` and rebuild. Do not use the negative-test image for runtime, FAR, or energy.

### 4.2 Single-task sweep (63 cells)

3 modes × frequencies `{10, 100, 1000}` × `B ∈ {64, 128, 256, 512, 1024, 2048, 4096}`. Ten rounds each. Dummy periodic task at `TARGET_FREQ_HZ`. Script: `thesis/03_rt_experiment/scripts/authreq_step3_sweep.ps1`. Logs: `thesis/03_rt_experiment/authreq_256k_sweep/raw/`. Summary: `summary/authreq_256k_sweep_summary.csv` and `summary/authreq_256k_far_floor_clamped_mean.md`.

Floor-clamped FAR mean at 1000 Hz (the row to reproduce):

| Mode | 64 | 128 | 256 | 512 | 1024 | 2048 | 4096 |
|---|---|---|---|---|---|---|---|
| SMARM | 1 | 1 | 1 | 1 | 1 | 0.5402 | 0.2719 |
| PRNG | 1 | 1 | 1 | 1 | 1 | 0.5543 | 0.2728 |
| FPE | 1 | 1 | 1 | 1 | 1 | 0.6182 | 0.3351 |

1000 Hz runtime means (ms): SMARM `328, 286, 264.8, 254, 249, 244, 242`. PRNG `3439, 1064, 460, 303, 261.5, 247, 243`. FPE `2014, 1129, 686, 465, 354, 297, 268`. `t_disabled` is essentially mode-independent: about `63, 121, 238, 471, 938, 1870, 3735` µs.

### 4.3 Energy (3 cells)

`B=1024`, modes 0, 1, 2. Ten rounds. 1000 Hz dummy task. Synchronized FNB58 + UART. At least 3 s of idle meter samples before the reset that starts the official capture, with the board already sitting in the “done” loop rather than mid-attestation. Output directory: `authreq_256k_sweep/energy_fnb58/`.

### 4.4 Multi-task `1000Hz1000Hz` (9 cells)

Modes `{0, 1, 2}` × `B ∈ {1024, 2048, 4096}`. Script: `thesis/03_rt_experiment/scripts/authreq_step_multitask_1000.ps1`. Logs and `authreq_mt1000_summary.csv`: `authreq_256k_sweep/multitask_1000Hz1000Hz/`. At `B=1024` every mode had 1499 on-time jobs and 0 misses per task (1 or 2 right-censored). At `B=2048` and `B=4096` the recorded-job miss ratio is above 0.99, and the ledger is shorter than 1500 because SysTick is masked for `t_disabled` longer than 1 ms.

### 4.5 Restore

After the matrix, rebuild and flash mode 0, `B=1024`, `ATTEST_AUTH_NEG_TEST=0`, `ATTEST_DMA_GUARD=1`, `ATTEST_NS_256K_REGION=1`, single-task FAR path. Confirm the 256 KiB banner and a clean round 1 (`Runtime=249 ms`, `NS=249/249`, `FAR=1.0000` on the FreeRTOS image).

## 5. Zephyr-specific constraints

- Keep one Secure partition API: init keys at boot, then one attest call with `(digest, request, report)`.
- Preserve big-endian `chal`, the low-32 FPE tweak, the constant-time bitmap scan, and “counter updates only after a successful finalize”.
- Preserve IRQ masking around each block hash only. Do not mask the whole traversal.
- DMA guard stays a read of channel-enable bits. Do not add a DMA-off/DMA-on helper on the attestation path.
- The harness master key lives in the Non-Secure image. With a 256 KiB attested NS image that key is inside the measured region. That matches this benchmark. It is not a deployment claim.
- Do not compare Zephyr numbers to the FreeRTOS paper energy/runtime table until the UART contract and the 256 KiB AuthReq flags match this file. TF-M IPC adds cost outside `t_disabled`; report it separately from the per-block IRQ-off time.
- Host scripts under `thesis/03_rt_experiment/scripts/authreq_*.ps1` and `authreq_mt1000_summarize.py` are the parsers to keep green. They were written for these strings.
