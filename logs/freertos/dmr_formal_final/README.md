# Final FreeRTOS NS256 DMR tables

Offline report for the post-KDF, T=1, NS256 formal deadline-miss ratio. The script only reads frozen captures and writes `FINAL_DMR_RESULTS.csv`.

## Authoritative inputs (artifact layout)

| Profile | Raw records in this clone | Anchor |
|---|---|---|
| Concurrent Sonar + Wheel, 10 Hz, 30 s | `../dmr_10Hz10Hz/dmr_10Hz10Hz_*` | Logged TIM2 release `r = T0 + (sched_wake_tick - tick0) * 1000`. These captures have no `tick0_tim2` line. |
| Wheel 100 Hz, 30 s | `../dmr_Wheel100Hz/dmr_Wheel100Hz_*` | `DMR_ANCHOR method=systick_edge`, release origin `tick0_tim2_us` |
| Wheel 1000 Hz, 3 s | `../dmr_Wheel1000Hz/dmr_Wheel1000Hz_*` | Same systick-edge anchor |

Only the Table 1 / 6 / 7 mode×\(B\) cells listed in `ARTIFACT_MANIFEST.md` are shipped
(no jitter archives). See that file for CSV headers and Fixed Formal DMR.

## Reproduce

From the artifact clone (after remapping paths in `reproduce_final_dmr.py` to the
sibling directories above, or via macOS `scripts/reproduce_paper_dmr.py`):

```text
python logs/freertos/dmr_formal_final/reproduce_final_dmr.py
```

The script rewrites `FINAL_DMR_RESULTS.csv` in this directory. Every run keeps its own `source_csv`, `csv_sha256`, `uart_sha256`, and `timing_sha256`. A configuration whose timing hashes differ is marked `table_row=yes` on every run. A configuration with one timing hash is marked `table_row=yes` on run 1 and `sibling` on runs 2 and 3.

DMR in the CSV is `miss / eligible` printed to six decimal places. The integer counts are exact.

## Documents

- `FINAL_DMR_TABLES.md` — publication tables
- `FINAL_DMR_INDEPENDENT_AUDIT.md` — audit of this recomputation
- `DMR_LIMITATIONS.md` — limits that stay attached to the numbers
- `FREERTOS_FINAL_EXPERIMENT_STATUS.md` — what this evidence does and does not support
