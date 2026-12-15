# Zephyr/TF-M AuthReq single-task Speed Sensor (Wheel) DMR

Harness: `SMARM_MT1000_ENABLE=1` + `SMARM_MT_WHEEL_ONLY=1` (SonarTask not started). `formal_dmr.csv` schema unchanged; `sonar_n=0`. Observed DMR = missed/eligible with missed = late + incomplete_miss + instr_lost. Fixed Formal DMR uses N=2999. Censored is not a miss. No `.tex` edits. Concurrent Dual logs were not modified.

## 10 Hz, wall 300 s (Wheel10)

| Mode | B | wheel_n | ontime | late | incomplete | censored | Observed DMR | Fixed Formal DMR (N=2999) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| no-att | - | 3001 | 2999 | 0 | 0 | 2 | 0.0000 | 0.0000 |
| original | 64 | 3001 | 2999 | 0 | 0 | 2 | 0.0000 | 0.0000 |
| original | 128 | 3001 | 2999 | 0 | 0 | 2 | 0.0000 | 0.0000 |
| original | 256 | 3001 | 2999 | 0 | 0 | 2 | 0.0000 | 0.0000 |
| original | 512 | 3001 | 2999 | 0 | 0 | 2 | 0.0000 | 0.0000 |
| original | 1024 | 3001 | 2999 | 0 | 0 | 2 | 0.0000 | 0.0000 |
| original | 2048 | 1908 | 2 | 1905 | 1 | 0 | 0.9990 | 0.6355 |
| original | 4096 | 971 | 1 | 969 | 1 | 0 | 0.9990 | 0.3234 |

