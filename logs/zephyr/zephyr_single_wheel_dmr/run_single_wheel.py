#!/usr/bin/env python3
"""Single-task Speed Sensor (Wheel) AuthReq DMR for Zephyr/TF-M NS256.

Default 12 cells: {100 Hz wall30, 1000 Hz wall3} x
{no-att, original@B=1024/2048/4096} plus legacy paths.
10 Hz wall300 campaign: no-att + original@B in
{64,128,256,512,1024,2048,4096} (8 cells) under wall300/.

Requires -DSMARM_MT_WHEEL_ONLY=1 on the MT1000 harness. Writes only under
zephyr_single_wheel_dmr/; does not touch concurrent Dual DMR logs or .tex.
"""
from __future__ import annotations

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
ROOT = Path("/home/laoamarin/smarmplus-artifact/logs/zephyr/zephyr_single_wheel_dmr")
RAW = ROOT / "raw"
LOGS = ROOT / "logs"
ART = ROOT / "artifacts"
BUILDS = ROOT / "builds"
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
BLOCKS = (1024, 2048, 4096)
BLOCKS_WALL300 = (64, 128, 256, 512, 1024, 2048, 4096)
ENV = os.environ.copy()
ENV["ZEPHYR_BASE"] = str(REPO)
ENV["ZEPHYR_SDK_INSTALL_DIR"] = str(SDK)

SWEEPS = (
    {
        "hz": 10,
        "profile": "Wheel10",
        "run": "wall300",
        "duration_us": 300_000_000,
        "period_us": 100_000,
        "nominal": 3000,
        "hard": 420.0,
        # Quiet until dump: warm 2s + obs 300s; must exceed that quiet window.
        "inactivity": 360.0,
        "gate": (400, 3100),
        "blocks": BLOCKS_WALL300,
    },
    {
        "hz": 100,
        "profile": "Wheel100",
        "run": "wall30",
        "duration_us": 30_000_000,
        "period_us": 10_000,
        "nominal": 3000,
        "hard": 180.0,
        "inactivity": 75.0,
        "gate": (300, 3050),
        "blocks": BLOCKS,
    },
    {
        "hz": 1000,
        "profile": "Wheel1000",
        "run": "wall3",
        "duration_us": 3_000_000,
        "period_us": 1_000,
        "nominal": 3000,
        "hard": 150.0,
        "inactivity": 60.0,
        "gate": (400, 3050),
        "blocks": BLOCKS,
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
    raw = path.read_bytes()
    text = raw.decode("utf-8", "replace").replace("\r", "")
    lines = text.split("\n")
    sess = text
    if "[INF] Starting bootloader" in text:
        sess = text[text.rfind("[INF] Starting bootloader") :]
        lines = sess.split("\n")
    repl = sess.count("\ufffd")
    prof = next((l for l in lines if l.startswith("profile=")), "")
    wall = next((l for l in lines if l.startswith("wall_start_us=")), "")
    nline = next((l for l in lines if l.startswith("sonar_n=")), "")
    obs = next((l for l in lines if l.startswith("OBS_WALL")), "")
    nominal = next((l for l in lines if l.startswith("nominal_jobs=")), "")
    clk = next((l for l in lines if l.startswith("DMR_CLOCK")), "")
    done = [l for l in lines if l.startswith("=== PHASE3 DMR done")]
    begin = next((i for i, l in enumerate(lines) if l == "BEGIN formal_dmr.csv"), -1)
    end = next((i for i, l in enumerate(lines) if l == "END formal_dmr.csv"), -1)
    header_ok = begin >= 0 and end > begin and lines[begin + 1] == CSV_HEADER
    rows = {"sonar": [], "wheel": []}
    bad = 0
    if header_ok:
        for l in lines[begin + 2 : end]:
            if not l.strip():
                continue
            parts = l.split(",")
            if len(parts) != 18:
                bad += 1
                continue
            task = parts[0]
            if task not in rows:
                bad += 1
                continue
            rows[task].append(
                {
                    "status": parts[9],
                    "r_us": parts[4],
                    "f_us": parts[7],
                }
            )
    nkv = kv(nline)
    sonar = task_stats(rows["sonar"], int(nkv.get("sonar_ovf", "0") or 0))
    wheel = task_stats(rows["wheel"], int(nkv.get("wheel_ovf", "0") or 0))
    return {
        "raw_bytes": len(raw),
        "repl": repl,
        "p": kv(prof),
        "wall": kv(wall),
        "n": nkv,
        "obs": {**kv(obs), **kv(nominal)},
        "clk": kv(clk),
        "done_lines": done,
        "header_ok": header_ok,
        "bad_rows": bad,
        "sonar": sonar,
        "wheel": wheel,
        "boot_wheel_only": "Wheel-only" in sess or "WheelTask" in sess,
        "has_sonar_task": "SonarTask profile=" in sess,
        "err": bool(ERR.search(raw)),
    }


def validate(path: Path, spec: dict, mode: str, block: int) -> tuple[bool, str, dict | None]:
    if not path.exists() or path.stat().st_size < 200:
        return False, "missing/short capture", None
    r = parse_bin(path)
    problems = []
    if r["err"]:
        problems.append("error_tag")
    if r["repl"]:
        problems.append(f"uart_repl={r['repl']}")
    if r["has_sonar_task"]:
        problems.append("SonarTask_started")
    if not r["done_lines"]:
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
    if "continuity_err_us" not in r["clk"]:
        problems.append("no DMR_CLOCK")
    if not r["header_ok"]:
        problems.append("csv_header")
    if r["bad_rows"]:
        problems.append(f"bad_rows={r['bad_rows']}")
    if int(r["n"].get("sonar_n", "-1")) != 0:
        problems.append(f"sonar_n={r['n'].get('sonar_n')}")
    if r["sonar"]["n"] != 0:
        problems.append(f"sonar_rows={r['sonar']['n']}")
    if r["wheel"] is None:
        problems.append("missing wheel")
    else:
        if r["wheel"]["n"] != int(r["n"].get("wheel_n", "-1")):
            problems.append(f"wheel_rows={r['wheel']['n']} wheel_n={r['n'].get('wheel_n')}")
        if int(r["n"].get("wheel_ovf", "1")) != 0:
            problems.append(f"wheel_ovf={r['n'].get('wheel_ovf')}")
        lo, hi = spec["gate"]
        if not (lo <= r["wheel"]["n"] <= hi):
            problems.append(f"wheel_n_gate={r['wheel']['n']} not in [{lo},{hi}]")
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
    for b in spec.get("blocks", BLOCKS):
        out.append(("original", 0, b))
    return out


def build(spec: dict, mode: str, mode_id: int, block: int, pristine: bool) -> tuple[int, Path]:
    name = cell_name(spec, mode, block)
    bdir = BUILDS / name
    no_att = 1 if mode == "no-att" else 0
    cmd = ["west", "build", "-b", BOARD, "-d", str(bdir)]
    if pristine or not (bdir / "build.ninja").exists():
        cmd += ["-p", "always"]
    cmd += [
        APP, "--",
        "-DSMARM_MT1000_ENABLE=1",
        "-DSMARM_MT_WHEEL_ONLY=1",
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
        text=True, timeout=1200,
    )
    (LOGS / f"{name}.build.log").write_text(" ".join(cmd) + "\n" + r.stdout)
    if r.returncode == 0:
        cfg = (bdir / "zephyr/.config").read_text()
        missing = []
        for key in (
            "CONFIG_FLASH_LOAD_OFFSET=0x40000",
            "CONFIG_FLASH_LOAD_SIZE=0x40000",
            "CONFIG_SYS_CLOCK_TICKS_PER_SEC=1000",
        ):
            if key not in cfg:
                missing.append(key)
        blob = " ".join(cmd) + "\n" + r.stdout
        for s in (
            "SMARM_MT_WHEEL_ONLY=1",
            f"SMARM_MT_HZ={spec['hz']}",
            f"SMARM_MT_NO_ATTEST={no_att}",
            "SMARM_MT1000_ENABLE=1",
        ):
            if s not in blob:
                missing.append(s)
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
            time.sleep(0.5)
            if select.select([fd], [], [], 0.3)[0]:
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
    if hexp.exists():
        shutil.copy2(hexp, art / "tfm_merged.hex")
    shutil.copy2(bdir / "zephyr/.config", art / "zephyr.config")
    lines = []
    for rel in ("zephyr/tfm_merged.hex", "zephyr/zephyr.elf", "tfm/bin/tfm_s.elf"):
        p = bdir / rel
        if p.exists():
            lines.append(f"{sha256(p)}  {rel}\n")
    (art / "SHA256SUMS").write_text("".join(lines))


def run_cell(spec: dict, mode: str, mode_id: int, block: int, pristine: bool) -> tuple[bool, dict | None]:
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
    rc, bdir = build(spec, mode, mode_id, block, pristine=pristine)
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


FORMAL_N = 2999


def formal_dmr(missed: int) -> float:
    return missed / FORMAL_N


def write_summary(results: list[dict]) -> None:
    header = (
        "| Mode | B | wheel_n | ontime | late | incomplete | censored | "
        "Observed DMR | Fixed Formal DMR (N=2999) |"
    )
    sep = "|---|---:|---:|---:|---:|---:|---:|---:|---:|"
    lines = [
        "# Zephyr/TF-M AuthReq single-task Speed Sensor (Wheel) DMR",
        "",
        "Harness: `SMARM_MT1000_ENABLE=1` + `SMARM_MT_WHEEL_ONLY=1` "
        "(SonarTask not started). `formal_dmr.csv` schema unchanged; "
        "`sonar_n=0`. Observed DMR = missed/eligible with missed = late + "
        "incomplete_miss + instr_lost. Fixed Formal DMR uses N=2999. "
        "Censored is not a miss. No `.tex` edits. Concurrent Dual logs "
        "were not modified.",
        "",
    ]
    titles = {
        10: "## 10 Hz, wall 300 s (Wheel10)",
        100: "## 100 Hz, wall 30 s (Wheel100)",
        1000: "## 1000 Hz, wall 3 s (Wheel1000)",
    }
    by_hz = {10: [], 100: [], 1000: []}
    for item in results:
        by_hz[item["hz"]].append(item)
    for hz in (10, 100, 1000):
        if not by_hz[hz]:
            continue
        lines += [titles[hz], "", header, sep]
        for item in by_hz[hz]:
            w = item["wheel"]
            incomplete = w.get("incomplete_miss", 0)
            lines.append(
                f"| {item['mode']} | {item['B']} | {w['n']} | {w['ontime']} | "
                f"{w['late']} | {incomplete} | {w['censored']} | "
                f"{fmt_dmr(w['dmr'])} | {fmt_dmr(formal_dmr(w['missed']))} |"
            )
        lines.append("")
    text = "\n".join(lines) + "\n"
    (ROOT / "SUMMARY.md").write_text(text)
    print(text, flush=True)


def preflight() -> None:
    lsusb = subprocess.run(["lsusb"], capture_output=True, text=True).stdout
    byid = sorted(p.name for p in Path("/dev/serial/by-id").iterdir()) if Path("/dev/serial/by-id").exists() else []
    st = Path(PORT).stat()
    text = "\n".join([
        "# Preflight — single-task Wheel DMR",
        "",
        f"- Serial port: `{PORT}` (st_mode={oct(st.st_mode)})",
        f"- by-id: `{byid}`",
        "- Board: NUCLEO-L552ZE-Q, `nucleo_l552ze_q/stm32l552xx/ns`.",
        "- AuthReq: `ATTEST_NS_256K_REGION=1`, `ATTEST_DMA_GUARD=1`, "
        "`ATTEST_AUTH_NEG_TEST=0`, `|M|=0x40000`.",
        "- Flags: `SMARM_MT1000_ENABLE=1`, `SMARM_MT_WHEEL_ONLY=1`.",
        "- Profiles: Wheel10/wall300, Wheel100/wall30, Wheel1000/wall3.",
        "- Task priorities: Wheel 4, Attest 7 (no Sonar).",
        f"- Output: `{ROOT}/`.",
        "",
        "```",
        lsusb.strip(),
        "```",
        "",
    ])
    (ROOT / "PREFLIGHT.md").write_text(text)
    log("preflight written")


def main() -> int:
    global ROOT, RAW, LOGS, ART, BUILDS
    only_hz = None
    if "--hz" in sys.argv:
        i = sys.argv.index("--hz")
        only_hz = int(sys.argv[i + 1])
    sweeps = [s for s in SWEEPS if only_hz is None or s["hz"] == only_hz]
    if not sweeps:
        log(f"no sweeps for --hz {only_hz}")
        return 2
    # 10 Hz wall300 campaign writes under wall300/ so legacy wall30 logs stay intact.
    if only_hz == 10 and sweeps[0]["run"] == "wall300":
        ROOT = ROOT / "wall300"
        RAW = ROOT / "raw"
        LOGS = ROOT / "logs"
        ART = ROOT / "artifacts"
        BUILDS = ROOT / "builds"
    for d in (RAW, LOGS, ART, BUILDS):
        d.mkdir(parents=True, exist_ok=True)
    if "--self-check" in sys.argv:
        # Parser smoke against dual log still has sonar; just exercise kv.
        assert kv("shuffle_mode=no-att B=1024 |M|=0x40000")["shuffle_mode"] == "no-att"
        log("self-check OK")
        return 0
    expected = sum(len(cells_for(s)) for s in sweeps)
    preflight()
    results: list[dict] = []
    fails = 0
    first = True
    abort = False
    for spec in sweeps:
        for mode, mode_id, block in cells_for(spec):
            ok, parsed = run_cell(spec, mode, mode_id, block, pristine=first)
            first = False
            if not ok or parsed is None:
                fails += 1
                log(f"FAIL cell hz={spec['hz']} mode={mode} B={block}")
                if mode == "no-att":
                    log("no-att failed; aborting remaining cells for this profile")
                    abort = True
                    break
                continue
            results.append(
                {
                    "hz": spec["hz"],
                    "mode": mode,
                    "B": "-" if mode == "no-att" else block,
                    "wheel": parsed["wheel"],
                }
            )
        if abort:
            break
    write_summary(results)
    log(f"done: {len(results)}/{expected} OK, fails={fails}")
    return 0 if fails == 0 and len(results) == expected else 1


if __name__ == "__main__":
    sys.exit(main())
