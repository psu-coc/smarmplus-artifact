# Zephyr/TF-M AuthReq end-to-end runtime @ 1000 Hz + gross board energy @ B=1024

Runtime source: finalized AuthReq FAR/Energy harness captures in
`logs/zephyr/far/raw/*_hz1000_*.bin` (copied into `raw/` here).
Same contract as Table 3: `ATTEST_NS_256K_REGION=1` (`|M|=256KiB @0x08040000`),
`ATTEST_DMA_GUARD=1`, concurrent `NormalTask` @ 1000 Hz, 10 rounds/config,
TIM2 end-to-end `Runtime=` for one shuffled traversal. No temporary harness edits;
concurrent Dual DMR / energy raw trees were not modified. No `.tex` edits.

Validation: **21/21** configs have 10 rounds, banner OK, `FAR mean=` present,
zero UART replacement characters, zero AuthReq/DMA/CMSE/fault tags.
Per-round runtime is bit-stable (std = 0.00 ms) on this board/image.

## 1) End-to-End Runtime (ms) — mean ± std over 10 rounds

| Mode | 64 | 128 | 256 | 512 | 1024 | 2048 | 4096 |
|---|---:|---:|---:|---:|---:|---:|---:|
| original | 289.0±0.00 | 248.0±0.00 | 227.0±0.00 | 217.0±0.00 | 212.0±0.00 | 208.0±0.00 | 206.0±0.00 |
| prng | 3236.0±0.00 | 985.0±0.00 | 412.0±0.00 | 264.0±0.00 | 224.0±0.00 | 211.0±0.00 | 207.0±0.00 |
| fpe | 3834.0±0.00 | 2020.0±0.00 | 1113.0±0.00 | 660.0±0.00 | 433.0±0.00 | 319.0±0.00 | 261.0±0.00 |

### Runtime mean only (ms)

| Mode | 64 | 128 | 256 | 512 | 1024 | 2048 | 4096 |
|---|---:|---:|---:|---:|---:|---:|---:|
| original | 289.0 | 248.0 | 227.0 | 217.0 | 212.0 | 208.0 | 206.0 |
| prng | 3236.0 | 985.0 | 412.0 | 264.0 | 224.0 | 211.0 | 207.0 |
| fpe | 3834.0 | 2020.0 | 1113.0 | 660.0 | 433.0 | 319.0 | 261.0 |

## 2) Gross Board Energy at B = 1024 (existing FNB58)

Source: `logs/zephyr/energy_fnb58/` (AuthReq, NormalTask @1000 Hz, 10 rounds,
FNIRSI FNB58). Overhead % is relative to SMARM (original).

| Mode | Runtime mean (ms) | Energy mean (mJ) | Energy min / max (mJ) | Energy overhead vs SMARM | Runtime overhead vs SMARM |
|---|---:|---:|---:|---:|---:|
| 0 original | 212.0 | 68.805 | 68.438 / 69.139 | +0.00% | +0.00% |
| 1 prng | 224.0 | 72.662 | 72.285 / 73.199 | +5.61% | +5.66% |
| 2 fpe | 433.0 | 141.989 | 141.232 / 142.678 | +106.36% | +104.25% |

### Also from FNB58 summary (power)

| Mode | Mean power (mW) | Idle power (mW) |
|---|---:|---:|
| 0 original | 321.8 | 320.6 |
| 1 prng | 322.0 | 319.9 |
| 2 fpe | 326.2 | 319.1 |
