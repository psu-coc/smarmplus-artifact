"""Summarize the 1000Hz1000Hz AuthReq multi-task UART captures."""
import csv
import re
import statistics
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "authreq_256k_sweep" / "multitask_1000Hz1000Hz"
ERR = re.compile(r"AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|SecureFault|HardFault")
DUMP = re.compile(
    r"shuffle_mode=(\S+) B=(\d+).*attest_rounds=(\d+) rounds_at_stop=(\d+) "
    r"rounds_boundary=(\d+) incomplete=(\d+) tdis_avg=(\d+) tdis_max=(\d+) "
    r"last_round_ms=(\d+)"
)
OBS = re.compile(r"attest_rounds_in_obs=(\d+)")
MISS = {"late", "incomplete_miss", "instr_lost"}


def one(path: Path) -> dict:
    text = path.read_text(encoding="utf-8", errors="replace")
    if ERR.search(text):
        raise SystemExit(f"error line in {path}")
    dump = DUMP.search(text)
    obs = OBS.search(text)
    if not dump or not obs:
        raise SystemExit(f"dump line missing in {path}")
    rows = []
    inside = False
    for line in text.splitlines():
        if line.startswith("BEGIN formal_dmr.csv"):
            inside = True
            continue
        if line.startswith("END formal_dmr.csv"):
            break
        if inside and line and not line.startswith("task,"):
            rows.append(line.split(","))
    if not rows:
        raise SystemExit(f"no formal_dmr rows in {path}")
    out = {
        "mode": dump.group(1),
        "B": int(dump.group(2)),
        "attest_rounds": int(dump.group(3)),
        "rounds_at_stop": int(dump.group(4)),
        "rounds_boundary": int(dump.group(5)),
        "incomplete": int(dump.group(6)),
        "tdis_avg_cy": int(dump.group(7)),
        "tdis_max_cy": int(dump.group(8)),
        "tdis_avg_us": round(int(dump.group(7)) / 110.0, 3),
        "last_round_ms": int(dump.group(9)),
        "attest_rounds_in_obs": int(obs.group(1)),
        "uart_error_lines": 0,
    }
    for task in ("sonar", "wheel"):
        subset = [r for r in rows if r[0] == task]
        counts = {}
        lat = []
        for r in subset:
            st = r[9]
            counts[st] = counts.get(st, 0) + 1
            if st == "ontime":
                lat.append(int(r[7]) - int(r[4]))
        missed = sum(counts.get(s, 0) for s in MISS)
        out[f"{task}_n"] = len(subset)
        out[f"{task}_ontime"] = counts.get("ontime", 0)
        out[f"{task}_missed"] = missed
        out[f"{task}_late"] = counts.get("late", 0)
        out[f"{task}_incomplete_miss"] = counts.get("incomplete_miss", 0)
        out[f"{task}_censored"] = counts.get("censored", 0)
        out[f"{task}_other"] = len(subset) - counts.get("ontime", 0) - missed - counts.get("censored", 0)
        out[f"{task}_lat_median_us"] = int(statistics.median(lat)) if lat else ""
        out[f"{task}_lat_max_us"] = max(lat) if lat else ""
    return out


def main() -> None:
    caps = sorted(ROOT.glob("authreq_mt1000_*/*_uart_capture.txt"))
    if len(caps) != 9:
        raise SystemExit(f"expected 9 captures, found {len(caps)}")
    order = {"original": 0, "prng": 1, "fpe": 2}
    rows = sorted((one(p) for p in caps), key=lambda r: (order[r["mode"]], r["B"]))
    dest = ROOT / "authreq_mt1000_summary.csv"
    with dest.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print(dest)
    for r in rows:
        print(
            f"{r['mode']:8} B={r['B']:<4} "
            f"sonar {r['sonar_ontime']}/{r['sonar_missed']} "
            f"med {r['sonar_lat_median_us']} max {r['sonar_lat_max_us']} "
            f"cens {r['sonar_censored']} | "
            f"wheel {r['wheel_ontime']}/{r['wheel_missed']} "
            f"med {r['wheel_lat_median_us']} max {r['wheel_lat_max_us']} "
            f"cens {r['wheel_censored']} | "
            f"rounds {r['attest_rounds']} tdis {r['tdis_avg_us']} us"
        )


if __name__ == "__main__":
    sys.exit(main())
