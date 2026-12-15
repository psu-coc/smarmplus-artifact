# FreeRTOS formal DMR raw logs (Tables 1 and 6)

NS256 (`ATTEST_NS_256K_REGION=1`, region `0x08040000/0x40000`), `RT_DMR_FORMAL=1`,
T=1, relative deadline \(D=P\). Captures were copied from the Windows experiment tree
`key_separation/ns256/additional_eval/dmr/` without re-running hardware.

## Paths shipped in this artifact

| Manuscript | Workload | Relative path |
|---|---|---|
| Table 1 | Single-task Speed Sensor 10 Hz (wall 300 s, \(N=2999\)) | `logs/freertos/dmr_gap_fill/single_wheel_10Hz_wall300/` |
| Table 1 | Single-task Speed Sensor 100 Hz (wall 30 s, \(N=2999\)) | `logs/freertos/dmr_Wheel100Hz/` |
| Table 1 | Single-task Speed Sensor 1000 Hz (wall 3 s, \(N=2999\)) | `logs/freertos/dmr_Wheel1000Hz/` |
| Table 6 | Concurrent Sonar+Speed Dual 10 Hz (wall 30 s, \(N=300\)/task) | `logs/freertos/dmr_10Hz10Hz/` |
| Summaries | Frozen CSV/MD + offline recompute helper | `logs/freertos/dmr_formal_final/` |

### Modes included

- `dmr_Wheel100Hz/`, `dmr_Wheel1000Hz/`: `noattest` + `original` for \(B \in \{64,128,256,512,1024,2048,4096\}\), runs `r1`–`r3`.
- `dmr_10Hz10Hz/`: `noattest` + `original` for all seven \(B\); `prng` and `fpe` for \(B \in \{1024,2048,4096\}\); runs `r1`–`r3`.

### Per-cell file schema

Each cell directory `dmr_<profile>_<mode>[_B<B>]_r<k>/` contains:

| File | Role |
|---|---|
| `*_formal_dmr.csv` | Per-job formal DMR rows (authoritative for Fixed Formal) |
| `*_uart_capture.txt` | Full UART dump |
| `*_obs_per_second.csv` | Per-second observation summary |
| `*_dmr_analysis.json` | Host-side analysis blob |
| `run_meta.txt` | Build/flash/host metadata |
| `provenance.txt` | Capture hashes / host timestamps |

**Wheel `formal_dmr.csv` header:**

```text
task,job_id,iter_ord,sched_wake_tick,r_us,d_us,s_us,f_us,window_open_us,status,status_code,flags,T0_us,Tend_us,tick0,tick0_tim2_us,period_us,D_equals_P
```

**Dual-10 `formal_dmr.csv` header** (no `tick0_tim2_us`):

```text
task,job_id,iter_ord,sched_wake_tick,r_us,d_us,s_us,f_us,window_open_us,status,status_code,flags,T0_us,Tend_us,tick0,period_us,D_equals_P
```

**`FINAL_DMR_RESULTS.csv` header:**

```text
profile,task,mode,B,run,source_csv,csv_sha256,uart_sha256,timing_sha256,anchor,T0,Tend,tick0,tick0_tim2,boot,continuity_err_us,eligible,ontime,late,unexec,incomplete,censored,miss,dmr,dup,r_mis,w_step_bad,blocked,n_capture_files,n_distinct_timing,table_row
```

Fixed Formal DMR used in the revised manuscript:

\[
\mathrm{DMR} = (N_{\mathrm{jobs}} - N_{\mathrm{ontime}}) / N_{\mathrm{jobs}}
\]

with \(N_{\mathrm{jobs}}=2999\) (Wheel 100/1000 Hz) or \(300\) per task (Dual 10 Hz).
Count `status=ontime` rows in `*_formal_dmr.csv` (per `task` for Dual).

`reproduce_final_dmr.py` still embeds the original Windows relative layout comments;
for artifact use, point `RAW_10` → `../dmr_10Hz10Hz` and wheel roots →
`../dmr_Wheel100Hz` / `../dmr_Wheel1000Hz` (only the shipped mode/B cells exist).
`scripts/reproduce_paper_dmr.py` (macOS) can parse these CSVs directly via the headers above.
