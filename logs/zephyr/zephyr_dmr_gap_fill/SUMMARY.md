# Zephyr/TF-M AuthReq concurrent Sonar + Speed DMR

> **Note:** the DMR values below are raw observed-row ratios (missed/eligible). The paper reports the fixed formal DMR over all expected releases in the window (unexecuted releases count as misses); reproduce it with `python3 scripts/reproduce_paper_dmr.py` from the repository root.

Speed sensor is the `wheel` task in `formal_dmr.csv`. DMR is missed/eligible. Missed = late + incomplete_miss + instr_lost. Censored is not a miss. 1000 Hz rows are the existing Dual-1000 logs (not re-run). No `.tex` edits.

All 20 new captures have one boot, `duration_us` equal to the programmed wall (30 s or 10 s), `Tend-T0` equal to that wall, zero UART replacement characters, and a `formal_dmr.csv` whose row counts match `sonar_n` and `wheel_n`. `no-att` is a B=1024 image with the attest task not started (`attest_rounds=0`). Large `continuity_err_us` at B=2048 and B=4096 is the same IRQ-off tick loss already present in the published 1000 Hz logs; it is not a truncated capture.

## 10 Hz, wall 30 s

| Mode | B | Sonar eligible | Sonar ontime | Sonar missed | Sonar censored | Sonar DMR | Speed eligible | Speed ontime | Speed missed | Speed censored | Speed DMR |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| no-att | - | 299 | 299 | 0 | 2 | 0.0000 | 299 | 299 | 0 | 2 | 0.0000 |
| original | 1024 | 299 | 299 | 0 | 2 | 0.0000 | 299 | 299 | 0 | 2 | 0.0000 |
| original | 2048 | 192 | 2 | 190 | 0 | 0.9896 | 192 | 2 | 190 | 0 | 0.9896 |
| original | 4096 | 99 | 1 | 98 | 0 | 0.9899 | 99 | 1 | 98 | 0 | 0.9899 |
| prng | 1024 | 299 | 299 | 0 | 2 | 0.0000 | 299 | 299 | 0 | 2 | 0.0000 |
| prng | 2048 | 194 | 2 | 192 | 0 | 0.9897 | 194 | 2 | 192 | 0 | 0.9897 |
| prng | 4096 | 99 | 1 | 98 | 0 | 0.9899 | 99 | 1 | 98 | 0 | 0.9899 |
| fpe | 1024 | 299 | 299 | 0 | 2 | 0.0000 | 299 | 299 | 0 | 2 | 0.0000 |
| fpe | 2048 | 230 | 4 | 226 | 0 | 0.9826 | 230 | 4 | 226 | 0 | 0.9826 |
| fpe | 4096 | 141 | 1 | 140 | 0 | 0.9929 | 141 | 1 | 140 | 0 | 0.9929 |

## 100 Hz, wall 10 s

| Mode | B | Sonar eligible | Sonar ontime | Sonar missed | Sonar censored | Sonar DMR | Speed eligible | Speed ontime | Speed missed | Speed censored | Speed DMR |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| no-att | - | 999 | 999 | 0 | 2 | 0.0000 | 999 | 999 | 0 | 2 | 0.0000 |
| original | 1024 | 999 | 999 | 0 | 2 | 0.0000 | 999 | 999 | 0 | 2 | 0.0000 |
| original | 2048 | 634 | 2 | 632 | 0 | 0.9968 | 634 | 2 | 632 | 0 | 0.9968 |
| original | 4096 | 327 | 1 | 326 | 0 | 0.9969 | 327 | 1 | 326 | 0 | 0.9969 |
| prng | 1024 | 999 | 999 | 0 | 2 | 0.0000 | 999 | 999 | 0 | 2 | 0.0000 |
| prng | 2048 | 644 | 2 | 642 | 0 | 0.9969 | 644 | 2 | 642 | 0 | 0.9969 |
| prng | 4096 | 329 | 1 | 328 | 0 | 0.9970 | 329 | 1 | 328 | 0 | 0.9970 |
| fpe | 1024 | 999 | 999 | 0 | 2 | 0.0000 | 999 | 999 | 0 | 2 | 0.0000 |
| fpe | 2048 | 764 | 4 | 760 | 0 | 0.9948 | 764 | 4 | 760 | 0 | 0.9948 |
| fpe | 4096 | 464 | 1 | 463 | 0 | 0.9978 | 465 | 1 | 464 | 0 | 0.9978 |

## 1000 Hz, wall 1.5 s (existing logs)

| Mode | B | Sonar eligible | Sonar ontime | Sonar missed | Sonar censored | Sonar DMR | Speed eligible | Speed ontime | Speed missed | Speed censored | Speed DMR |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0 original | 1024 | 1498 | 1498 | 0 | 1 | 0.0000 | 1499 | 1499 | 0 | 1 | 0.0000 |
| 0 original | 2048 | 1064 | 4 | 1060 | 0 | 0.9962 | 1065 | 5 | 1060 | 0 | 0.9953 |
| 0 original | 4096 | 483 | 2 | 481 | 0 | 0.9959 | 484 | 3 | 481 | 0 | 0.9938 |
| 1 prng | 1024 | 1498 | 1498 | 0 | 1 | 0.0000 | 1499 | 1499 | 0 | 1 | 0.0000 |
| 1 prng | 2048 | 974 | 2 | 972 | 0 | 0.9979 | 975 | 3 | 972 | 0 | 0.9969 |
| 1 prng | 4096 | 520 | 1 | 519 | 0 | 0.9981 | 521 | 2 | 519 | 0 | 0.9962 |
| 2 fpe | 1024 | 1498 | 1498 | 0 | 2 | 0.0000 | 1499 | 1499 | 0 | 2 | 0.0000 |
| 2 fpe | 2048 | 1125 | 1 | 1124 | 0 | 0.9991 | 1126 | 2 | 1124 | 0 | 0.9982 |
| 2 fpe | 4096 | 710 | 1 | 709 | 0 | 0.9986 | 711 | 2 | 709 | 0 | 0.9972 |

