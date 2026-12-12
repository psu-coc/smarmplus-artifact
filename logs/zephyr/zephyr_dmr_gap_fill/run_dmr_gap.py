#!/usr/bin/env python3
"""Concurrent Sonar + Speed (wheel) AuthReq DMR gap-fill.

Sweep 1: 10 Hz, wall 30 s. Sweep 2: 100 Hz, wall 10 s.
Each sweep: no-att baseline, then original/prng/fpe at B in {1024,2048,4096}.

Same NS256 AuthReq image, task priorities, and formal_dmr.csv schema as the
finalized 1000 Hz wall15 harness. Does not write into dmr_1000Hz1000Hz/.
An incomplete capture is flashed and captured once more.
"""
from __future__ import annotations

import csv
import hashlib
import os
import re
import select
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

REPO = Path("/home/laoamarin/Desktop/master/zephyr")
APP = "samples/tfm_integration/smarm_experiment"
BOARD = "nucleo_l552ze_q/stm32l552xx/ns"
ROOT = Path("/home/laoamarin/smarmplus-artifact/logs/zephyr/zephyr_dmr_gap_fill")
RAW = ROOT / "raw"
LOGS = ROOT / "logs"
ART = ROOT / "artifacts"
BUILDS = ROOT / "builds"
REF1000 = Path("/home/laoamarin/smarmplus-artifact/logs/zephyr/dmr_1000Hz1000Hz/raw")
SDK = Path("/home/laoamarin/zephyr-sdk-0.16.5")
OPENOCD = str(SDK / "sysroots/x86_64-pokysdk-linux/usr/bin/openocd")
SCRIPTS = str(SDK / "sysroots/x86_64-pokysdk-linux/usr/share/openocd/scripts")
PORT = "/dev/ttyACM0"
BOOT = b"[INF] Starting bootloader"
ERR = re.compile(
    rb"AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|SecureFault|HardFault|"
    rb"FATAL ERROR|>>> ZEPHYR FATAL"
)
CSV_HEADER = (
    "task,job_id,iter_ord,sched_wake_tick,r_us,d_us,s_us,f_us,"
    "window_open_us,status,status_code,flags,"
    "T0_us,Tend_us,tick0,tick0_tim2_us,period_us,D_equals_P"
)
MODES = {0: "original", 1: "prng", 2: "fpe"}
BLOCKS = (1024, 2048, 4096)
CPU_HZ = 110_000_000
ENV = os.environ.copy()
ENV["ZEPHYR_BASE"] = str(REPO)
ENV["ZEPHYR_SDK_INSTALL_DIR"] = str(SDK)

SWEEPS = (
    {
        "hz": 10,
        "profile": "10Hz10Hz",
        "run": "wall30",
        "duration_us": 30_000_000,
        "period_us": 100_000,
        "nominal": 300,
        "hard": 200.0,
        "inactivity": 75.0,
        "gate": (280, 320),
    },
    {
        "hz": 100,
        "profile": "100Hz100Hz",
        "run": "wall10",
        "duration_us": 10_000_000,
        "period_us": 10_000,
        "nominal": 1000,
        "hard": 170.0,
        "inactivity": 50.0,
        "gate": (970, 1020),
    },
)


def log(msg: str) -> None:
    line = time.strftime("%H:%M:%S ") + msg
    print(line, flush=True)
    with open(ROOT / "sweep.log", "a") as f:
        f.write(line + "\n")


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def kv(line: str) -> dict:
    return dict(re.findall(r"(\S+?)=(no-att|-?[\w.]+)", line))


def task_stats(rows, ovf: int) -> dict:
    st = {k: 0 for k in ("ontime", "late", "incomplete_miss", "censored", "instr_lost")}
    lat = []
    for r in rows:
        st[r["status"]] = st.get(r["status"], 0) + 1
        if r["status"] == "ontime":
            lat.append(int(r["f_us"]) - int(r["r_us"]))
    missed = st["late"] + st["incomplete_miss"] + st["instr_lost"] + ovf
    eligible = len(rows) + ovf - st["censored"]
    ratio = (missed / eligible) if eligible else None
    return {
        "n": len(rows),
        **st,
        "ovf": ovf,
        "missed": missed,
        "eligible": eligible,
        "dmr": ratio,
        "lat_med_us": statistics.median(lat) if lat else None,
        "lat_max_us": max(lat) if lat else None,
    }


def parse_bin(path: Path) -> dict:
    data = path.read_bytes()
    text = data.decode("utf-8", "replace")
    sess = text[text.find("[INF] Starting bootloader"):]
    lines = sess.replace("\r", "").split("\n")
    prof = next((l for l in lines if l.startswith("profile=")), "")
    sonar_n = next((l for l in lines if l.startswith("sonar_n=")), "")
    wall = next((l for l in lines if l.startswith("wall_start_us=")), "")
    obs_wall = next((l for l in lines if l.startswith("OBS_WALL")), "")
    nominal = next((l for l in lines if l.startswith("nominal_jobs=")), "")
    clk = next((l for l in lines if l.startswith("DMR_CLOCK")), "")
    rce = next((l for l in lines if l.startswith("attest_rc_errors=")), "")
    rin = next((l for l in lines if l.startswith("attest_rounds_in_obs=")), "")
    done = [l for l in lines if l.startswith("=== PHASE3 DMR done")]
    try:
        b = lines.index("BEGIN formal_dmr.csv")
        e = lines.index("END formal_dmr.csv")
    except ValueError:
        b = e = -1
    header = lines[b + 1] if b >= 0 and b + 1 < len(lines) else ""
    body = lines[b + 2:e] if b >= 0 else []
    rows = []
    bad = 0
    for line in body:
        if not line:
            continue
        parts = line.split(",")
        if len(parts) != 18:
            bad += 1
            continue
        rows.append({
            "task": parts[0],
            "status": parts[9],
            "f_us": parts[7],
            "r_us": parts[4],
        })
    n = kv(sonar_n) if sonar_n else {}
    p = kv(prof) if prof else {}
    return {
        "raw_sha256": hashlib.sha256(data).hexdigest(),
        "bytes": len(data),
        "replacement_chars": sess.count("\ufffd"),
        "boots": sess.count("[INF] Starting bootloader"),
        "error_lines": len(ERR.findall(sess.encode("utf-8", "replace"))),
        "done_lines": done,
        "profile_line": prof,
        "p": p,
        "n": n,
        "wall": kv(wall) if wall else {},
        "obs": {**(kv(obs_wall) if obs_wall else {}), **(kv(nominal) if nominal else {})},
        "clk": kv(clk) if clk else {},
        "attest_rc_errors": int(kv(rce).get("attest_rc_errors", "-1")) if rce else -1,
        "rounds_in_obs": int(kv(rin).get("attest_rounds_in_obs", "-1")) if rin else -1,
        "header_ok": header == CSV_HEADER,
        "bad_rows": bad,
        "rows": rows,
        "sonar": task_stats(
            [r for r in rows if r["task"] == "sonar"], int(n.get("sonar_ovf", "0") or 0)
        ) if n else None,
        "wheel": task_stats(
            [r for r in rows if r["task"] == "wheel"], int(n.get("wheel_ovf", "0") or 0)
        ) if n else None,
    }


def validate(path: Path, spec: dict, mode: str, block: int) -> tuple[bool, str, dict]:
    r = parse_bin(path)
    problems = []
    if r["boots"] != 1:
        problems.append(f"boots={r['boots']}")
    if r["replacement_chars"]:
        problems.append(f"replacement_chars={r['replacement_chars']}")
    if r["error_lines"]:
        problems.append(f"error_lines={r['error_lines']}")
    if r["attest_rc_errors"] != 0:
        problems.append(f"attest_rc_errors={r['attest_rc_errors']}")
    expect_done = f"=== PHASE3 DMR done profile={spec['profile']} run={spec['run']}. Idle. ==="
    if r["done_lines"] != [expect_done]:
        problems.append(f"done={r['done_lines']!r}")
    p = r["p"]
    if p.get("profile") != spec["profile"] or p.get("run") != spec["run"]:
        problems.append(f"profile={p.get('profile')} run={p.get('run')}")
    if p.get("shuffle_mode") != mode:
        problems.append(f"shuffle_mode={p.get('shuffle_mode')}")
    if str(p.get("B")) != str(block):
        problems.append(f"B={p.get('B')}")
    if p.get("|M|") != "0x40000":
        problems.append(f"|M|={p.get('|M|')}")
    if p.get("incomplete") != "0":
        problems.append(f"incomplete={p.get('incomplete')}")
    obs = r["obs"]
    if obs.get("duration_us") != str(spec["duration_us"]):
        problems.append(f"duration_us={obs.get('duration_us')}")
    if obs.get("P_us") != str(spec["period_us"]):
        problems.append(f"P_us={obs.get('P_us')}")
    if obs.get("nominal_jobs") != str(spec["nominal"]):
        problems.append(f"nominal_jobs={obs.get('nominal_jobs')}")
    if "T0" in obs and "Tend" in obs:
        if int(obs["Tend"]) - int(obs["T0"]) != spec["duration_us"]:
            problems.append(f"Tend-T0={int(obs['Tend']) - int(obs['T0'])}")
    else:
        problems.append("missing T0/Tend")
    elapsed = r["wall"].get("wall_sensor_elapsed_us")
    if elapsed != str(spec["duration_us"]):
        problems.append(f"wall_sensor_elapsed_us={elapsed}")
    # Tick/TIM2 continuity is diagnostic. Published 1000 Hz B=2048/4096 logs
    # have a large continuity_err because IRQ-off blocks exceed the 1 ms tick.
    # A missing DMR_CLOCK line still means the dump was cut off.
    if "continuity_err_us" not in r["clk"]:
        problems.append("no DMR_CLOCK")
    if not r["header_ok"]:
        problems.append("csv_header")
    if r["bad_rows"]:
        problems.append(f"bad_rows={r['bad_rows']}")
    if r["sonar"] is None or r["wheel"] is None:
        problems.append("missing task counts")
    else:
        if r["sonar"]["n"] != int(r["n"].get("sonar_n", "-1")):
            problems.append(f"sonar_rows={r['sonar']['n']} sonar_n={r['n'].get('sonar_n')}")
        if r["wheel"]["n"] != int(r["n"].get("wheel_n", "-1")):
            problems.append(f"wheel_rows={r['wheel']['n']} wheel_n={r['n'].get('wheel_n')}")
        if int(r["n"].get("sonar_ovf", "1")) != 0 or int(r["n"].get("wheel_ovf", "1")) != 0:
            problems.append(
                f"ovf={r['n'].get('sonar_ovf')}/{r['n'].get('wheel_ovf')}"
            )
    if mode == "no-att" and int(p.get("attest_rounds", "-1")) != 0:
        problems.append(f"no-att rounds={p.get('attest_rounds')}")
    ok = not problems
    return ok, "; ".join(problems) if problems else "complete", r


def cell_name(spec: dict, mode: str, block: int) -> str:
    if mode == "no-att":
        return f"hz{spec['hz']}_no-att"
    return f"hz{spec['hz']}_{mode}_b{block}"


def cells_for(spec: dict):
    out = [("no-att", 0, 1024)]
    for m, name in MODES.items():
        for b in BLOCKS:
            out.append((name, m, b))
    return out


def build(spec: dict, mode: str, mode_id: int, block: int) -> tuple[int, Path]:
    name = cell_name(spec, mode, block)
    bdir = BUILDS / name
    no_att = 1 if mode == "no-att" else 0
    cmd = [
        "west", "build", "-b", BOARD, "-d", str(bdir), "-p", "always", APP, "--",
        "-DSMARM_MT1000_ENABLE=1",
        "-DATTEST_NS_256K_REGION=1",
        f"-DATTEST_SHUFFLE_MODE={mode_id}",
        f"-DATTEST_BLOCK_SIZE={block}",
        "-DATTEST_DMA_GUARD=1",
        "-DATTEST_AUTH_NEG_TEST=0",
        "-DSMARM_MT_HZ=" + str(spec["hz"]),
        "-DSMARM_MT_NO_ATTEST=" + str(no_att),
    ]
    r = subprocess.run(
        cmd, cwd=REPO, env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, timeout=900,
    )
    (LOGS / f"{name}.build.log").write_text(" ".join(cmd) + "\n" + r.stdout)
    if r.returncode == 0:
        blob = r.stdout + "\n" + " ".join(cmd)
        need = [
            f"SMARM_MT_HZ={spec['hz']}",
            f"SMARM_MT_NO_ATTEST={no_att}",
            "ATTEST_NS_256K_REGION=1",
            "ATTEST_DMA_GUARD=1",
            "ATTEST_AUTH_NEG_TEST=0",
            "SMARM_MT1000_ENABLE=1",
        ]
        missing = [s for s in need if s not in blob and s not in " ".join(cmd)]
        cfg = (bdir / "zephyr/.config").read_text()
        for key in (
            "CONFIG_FLASH_LOAD_OFFSET=0x40000",
            "CONFIG_FLASH_LOAD_SIZE=0x40000",
            "CONFIG_SYS_CLOCK_TICKS_PER_SEC=1000",
        ):
            if key not in cfg:
                missing.append(key)
        if missing:
            log(f"{name}: config check failed {missing}")
            return 2, bdir
    return r.returncode, bdir


def capture(out_path: Path, spec: dict) -> tuple[int, str]:
    subprocess.run(
        ["stty", "-F", PORT, "115200", "cs8", "-cstopb", "-parenb", "raw",
         "-echo", "-ixon", "-ixoff", "clocal", "cread"],
        check=True,
    )
    fd = os.open(PORT, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    t_end = time.monotonic() + 0.3
    while time.monotonic() < t_end:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                os.read(fd, 65536)
            except BlockingIOError:
                pass
    rr = subprocess.run(
        [OPENOCD, "-s", SCRIPTS, "-f", "board/st_nucleo_l5.cfg",
         "-c", "init", "-c", "reset run", "-c", "shutdown"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=40,
    )
    buf = bytearray()
    deadline = time.monotonic() + spec["hard"]
    last = time.monotonic()
    last_log = time.monotonic()
    reason = "hard_timeout"
    done_pat = (
        f"=== PHASE3 DMR done profile={spec['profile']} run={spec['run']}. Idle. ==="
    ).encode()
    while time.monotonic() < deadline:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                data = os.read(fd, 65536)
            except BlockingIOError:
                data = b""
            if data:
                buf.extend(data)
                last = time.monotonic()
        sess = buf[buf.find(BOOT):] if BOOT in buf else buf
        if done_pat in sess:
            time.sleep(0.4)
            if select.select([fd], [], [], 0.2)[0]:
                try:
                    buf.extend(os.read(fd, 65536))
                except BlockingIOError:
                    pass
            reason = "dmr_done"
            break
        if time.monotonic() - last > spec["inactivity"]:
            reason = "inactivity_timeout"
            break
        if time.monotonic() - last_log > 10:
            log(f"  capturing {len(buf)} bytes, quiet {time.monotonic() - last:.0f}s")
            last_log = time.monotonic()
    os.close(fd)
    out_path.write_bytes(bytes(buf))
    return rr.returncode, reason


def flash_and_capture(spec: dict, mode: str, block: int, bdir: Path) -> tuple[bool, str, dict | None]:
    name = cell_name(spec, mode, block)
    fr = None
    for attempt in (1, 2):
        fr = subprocess.run(
            ["west", "flash", "-r", "openocd", "-d", str(bdir)],
            cwd=REPO, env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, timeout=180,
        )
        (LOGS / f"{name}.flash{attempt}.log").write_text(fr.stdout)
        if fr.returncode == 0:
            break
        log(f"{name}: flash attempt {attempt} rc={fr.returncode}")
    if fr is None or fr.returncode != 0:
        return False, "flash_failed", None
    time.sleep(0.5)
    raw = RAW / f"{name}.bin"
    rrc, reason = capture(raw, spec)
    ok, info, parsed = validate(raw, spec, mode, block)
    detail = f"reset_rc={rrc} reason={reason} {info}"
    if rrc != 0 or reason != "dmr_done":
        ok = False
        detail = f"reset_rc={rrc} reason={reason}; {info}"
    return ok, detail, parsed


def archive(name: str, bdir: Path) -> None:
    art = ART / name
    art.mkdir(parents=True, exist_ok=True)
    hexp = bdir / "zephyr/tfm_merged.hex"
    shutil.copy2(hexp, art / "tfm_merged.hex")
    shutil.copy2(bdir / "zephyr/.config", art / "zephyr.config")
    lines = []
    for rel in ("zephyr/tfm_merged.hex", "zephyr/zephyr.elf", "tfm/bin/tfm_s.elf"):
        p = bdir / rel
        if p.exists():
            lines.append(f"{sha256(p)}  {rel}\n")
    (art / "SHA256SUMS").write_text("".join(lines))


def run_cell(spec: dict, mode: str, mode_id: int, block: int) -> tuple[bool, dict | None]:
    name = cell_name(spec, mode, block)
    if (RAW / f"{name}.done").exists() or (RAW / f"{name}.bin").exists():
        ok, info, parsed = validate(RAW / f"{name}.bin", spec, mode, block)
        if ok:
            (RAW / f"{name}.done").write_text(info + "\n")
            log(f"{name}: existing capture OK, skipping rebuild ({info})")
            shutil.rmtree(BUILDS / name, ignore_errors=True)
            return True, parsed
        if (RAW / f"{name}.done").exists():
            log(f"{name}: done marker but recheck FAIL {info}")
            return False, None
    t0 = time.monotonic()
    rc, bdir = build(spec, mode, mode_id, block)
    log(f"{name}: build rc={rc} ({time.monotonic() - t0:.0f}s)")
    if rc != 0:
        return False, None
    archive(name, bdir)
    parsed = None
    ok = False
    info = ""
    for attempt in (1, 2):
        t1 = time.monotonic()
        ok, info, parsed = flash_and_capture(spec, mode, block, bdir)
        log(f"{name}: attempt {attempt} {'OK' if ok else 'FAIL'} {info} "
            f"({time.monotonic() - t1:.0f}s)")
        if ok:
            break
        fail_path = RAW / f"{name}.fail{attempt}.bin"
        if (RAW / f"{name}.bin").exists():
            shutil.copy2(RAW / f"{name}.bin", fail_path)
        if attempt == 1:
            log(f"{name}: incomplete, retrying once")
    if ok and parsed is not None:
        (RAW / f"{name}.done").write_text(info + "\n")
        shutil.rmtree(bdir, ignore_errors=True)
    return ok, parsed


def fmt_dmr(v) -> str:
    return "-" if v is None else f"{v:.4f}"


def row_md(label: str, block, sonar: dict, wheel: dict) -> str:
    return (
        f"| {label} | {block} | {sonar['eligible']} | {sonar['ontime']} | {sonar['missed']} | "
        f"{sonar['censored']} | {fmt_dmr(sonar['dmr'])} | {wheel['eligible']} | {wheel['ontime']} | "
        f"{wheel['missed']} | {wheel['censored']} | {fmt_dmr(wheel['dmr'])} |"
    )


def write_summary(results: list[dict]) -> None:
    header = (
        "| Mode | B | Sonar eligible | Sonar ontime | Sonar missed | Sonar censored | Sonar DMR | "
        "Speed eligible | Speed ontime | Speed missed | Speed censored | Speed DMR |"
    )
    sep = "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"
    lines = [
        "# Zephyr/TF-M AuthReq concurrent Sonar + Speed DMR",
        "",
        "Speed sensor is the `wheel` task in `formal_dmr.csv`. "
        "DMR is missed/eligible. Missed = late + incomplete_miss + instr_lost. "
        "Censored is not a miss. 1000 Hz rows are the existing Dual-1000 logs "
        "(not re-run). No `.tex` edits.",
        "",
    ]
    by_hz = {10: [], 100: []}
    for item in results:
        by_hz[item["hz"]].append(item)
    titles = {
        10: "## 10 Hz, wall 30 s",
        100: "## 100 Hz, wall 10 s",
    }
    for hz in (10, 100):
        lines += [titles[hz], "", header, sep]
        for item in by_hz[hz]:
            lines.append(row_md(item["mode"], item["B"], item["sonar"], item["wheel"]))
        lines.append("")
    lines += ["## 1000 Hz, wall 1.5 s (existing logs)", "", header, sep]
    for m, name in MODES.items():
        for b in BLOCKS:
            path = REF1000 / f"mt1000_mode{m}_{name}_b{b}.bin"
            r = parse_bin(path)
            lines.append(row_md(f"{m} {name}", b, r["sonar"], r["wheel"]))
    lines.append("")
    text = "\n".join(lines) + "\n"
    (ROOT / "SUMMARY.md").write_text(text)
    print(text, flush=True)


def self_check() -> None:
    path = REF1000 / "mt1000_mode0_original_b1024.bin"
    r = parse_bin(path)
    assert r["header_ok"], "csv header drifted"
    assert r["sonar"]["ontime"] == 1498
    assert r["sonar"]["censored"] == 1
    assert r["sonar"]["missed"] == 0
    assert r["sonar"]["eligible"] == 1498
    assert r["wheel"]["ontime"] == 1499
    assert r["wheel"]["censored"] == 1
    assert r["p"]["|M|"] == "0x40000"
    assert r["obs"]["duration_us"] == "1500000"
    assert r["wall"]["wall_sensor_elapsed_us"] == "1500000"
    assert r["obs"]["tick_delta"] == "1499"
    assert abs(int(r["clk"]["continuity_err_us"])) <= 2
    assert kv("shuffle_mode=no-att B=1024 |M|=0x40000")["shuffle_mode"] == "no-att"
    log("self-check OK against existing Dual-1000 original B=1024 log")


def preflight() -> None:
    lsusb = subprocess.run(["lsusb"], capture_output=True, text=True).stdout
    byid = sorted(p.name for p in Path("/dev/serial/by-id").iterdir())
    st = Path(PORT).stat()
    text = "\n".join([
        "# Preflight",
        "",
        f"- Serial port: `{PORT}` (st_mode={oct(st.st_mode)})",
        f"- by-id: `{byid}`",
        "- OpenOCD probe (before this sweep): STLINK V2J34M25 VID:PID 0483:374B, "
        "target voltage 3.258 V, SWD DPIDR 0x0be12477, Cortex-M33 r0p2.",
        "- Board: NUCLEO-L552ZE-Q, `nucleo_l552ze_q/stm32l552xx/ns`.",
        "- AuthReq flags: `ATTEST_NS_256K_REGION=1`, `ATTEST_DMA_GUARD=1`, "
        "`ATTEST_AUTH_NEG_TEST=0`, `|M|=0x40000` at `0x08040000`.",
        "- Task priorities (unchanged): Wheel 4, Sonar 5, Attest 7. "
        "no-att does not start Attest.",
        "- CSV schema: `formal_dmr.csv` header identical to Dual-1000.",
        "- Output: `logs/zephyr/zephyr_dmr_gap_fill/` (Dual-1000 raw logs are not written).",
        "",
        "```",
        lsusb.strip(),
        "```",
        "",
    ])
    (ROOT / "PREFLIGHT.md").write_text(text)
    log("preflight written; Dual-1000 directory is not an output path")


def main() -> int:
    for d in (RAW, LOGS, ART, BUILDS):
        d.mkdir(parents=True, exist_ok=True)
    if "--self-check" in sys.argv:
        self_check()
        return 0
    self_check()
    preflight()
    results = []
    failures = []
    for spec in SWEEPS:
        gated = False
        for mode, mode_id, block in cells_for(spec):
            name = cell_name(spec, mode, block)
            ok, parsed = run_cell(spec, mode, mode_id, block)
            if not ok or parsed is None:
                failures.append(name)
                if mode == "no-att" and not gated:
                    log(f"{name}: baseline incomplete after retry; stopping this sweep")
                    break
                continue
            lo, hi = spec["gate"]
            if mode == "no-att":
                se, we = parsed["sonar"]["eligible"], parsed["wheel"]["eligible"]
                log(f"{name}: eligible sonar={se} speed={we} (gate {lo}..{hi})")
                if not (lo <= se <= hi and lo <= we <= hi):
                    log(f"{name}: observation window outside gate; stopping this sweep")
                    failures.append(name + ":window")
                    break
                gated = True
            results.append({
                "hz": spec["hz"],
                "mode": mode,
                "B": "-" if mode == "no-att" else block,
                "sonar": parsed["sonar"],
                "wheel": parsed["wheel"],
            })
            write_summary(results)
    log(f"sweep end failures={failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
