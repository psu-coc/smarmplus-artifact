# Zephyr/TF-M AuthReq single-task Speed Sensor (Wheel) DMR

> **Note:** the DMR values below are raw observed-row ratios (missed/eligible). The paper reports the fixed formal DMR over all expected releases in the window (unexecuted releases count as misses); reproduce it with `python3 scripts/reproduce_paper_dmr.py` from the repository root.

Harness: `SMARM_MT1000_ENABLE=1` + `SMARM_MT_WHEEL_ONLY=1` (SonarTask not started). `formal_dmr.csv` schema unchanged; `sonar_n=0`. DMR = missed/eligible with missed = late + incomplete_miss + instr_lost. Censored is not a miss. No `.tex` edits. Concurrent Dual logs were not modified.

## 10 Hz, wall 30 s (Wheel10)

| Mode | B | Speed eligible | Speed ontime | Speed missed | Speed censored | Speed DMR |
|---|---:|---:|---:|---:|---:|---:|
| no-att | - | 299 | 299 | 0 | 2 | 0.0000 |
| original | 1024 | 299 | 299 | 0 | 2 | 0.0000 |
| original | 2048 | 192 | 2 | 190 | 0 | 0.9896 |
| original | 4096 | 98 | 1 | 97 | 0 | 0.9898 |

## 100 Hz, wall 30 s (Wheel100)

| Mode | B | Speed eligible | Speed ontime | Speed missed | Speed censored | Speed DMR |
|---|---:|---:|---:|---:|---:|---:|
| no-att | - | 2999 | 2999 | 0 | 2 | 0.0000 |
| original | 1024 | 2999 | 2999 | 0 | 2 | 0.0000 |
| original | 2048 | 1913 | 2 | 1911 | 0 | 0.9990 |
| original | 4096 | 972 | 1 | 971 | 0 | 0.9990 |

## 1000 Hz, wall 3 s (Wheel1000)

| Mode | B | Speed eligible | Speed ontime | Speed missed | Speed censored | Speed DMR |
|---|---:|---:|---:|---:|---:|---:|
| no-att | - | 2998 | 2998 | 0 | 2 | 0.0000 |
| original | 1024 | 2998 | 2998 | 0 | 2 | 0.0000 |
| original | 2048 | 1921 | 5 | 1916 | 0 | 0.9974 |
| original | 4096 | 971 | 2 | 969 | 0 | 0.9979 |

