#!/usr/bin/env python3
"""AuthReq 63-config single-task FAR sweep (ZEPHYR_PORTING_SPEC.md 4.2).

Builds one config ahead while the previous one is flashed and captured.
Per config: west build -p always, west flash -r openocd, open /dev/ttyACM0
(115200 8N1 raw) before an OpenOCD reset, capture until the line FAR mean=.
Resumable: configs with an existing raw/<cfg>.done marker are skipped.
"""
import hashlib, os, queue, re, select, shutil, subprocess, sys, threading, time
from pathlib import Path

from _paths import harness_root, openocd_bin, openocd_scripts, zephyr_base

REPO = zephyr_base()
APP = 'samples/tfm_integration/smarm_experiment'
BOARD = 'nucleo_l552ze_q/stm32l552xx/ns'
ROOT = harness_root('far')
RAW = ROOT / 'raw'
LOGS = ROOT / 'logs'
ART = ROOT / 'artifacts'
BUILDS = harness_root('builds')
OPENOCD = openocd_bin()
SCRIPTS = openocd_scripts()
BOOT = b'[INF] Starting bootloader'
MODES = {0: 'original', 1: 'prng', 2: 'fpe'}
FREQS = (10, 100, 1000)
BLOCKS = (64, 128, 256, 512, 1024, 2048, 4096)


def log(msg):
    line = time.strftime('%H:%M:%S ') + msg
    print(line, flush=True)
    with open(ROOT / 'sweep.log', 'a') as f:
        f.write(line + '\n')


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def cfg_name(m, hz, b):
    return f'mode{m}_{MODES[m]}_hz{hz}_b{b}'


def build(m, hz, b):
    name = cfg_name(m, hz, b)
    bdir = BUILDS / name
    cmd = ['west', 'build', '-b', BOARD, '-d', str(bdir), '-p', 'always', APP, '--',
           '-DATTEST_NS_256K_REGION=1', f'-DATTEST_SHUFFLE_MODE={m}',
           f'-DATTEST_BLOCK_SIZE={b}', f'-DTARGET_FREQ_HZ={hz}',
           '-DATTEST_DMA_GUARD=1', '-DATTEST_AUTH_NEG_TEST=0']
    r = subprocess.run(cmd, cwd=REPO, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True, timeout=900)
    (LOGS / f'{name}.build.log').write_text(' '.join(cmd) + '\n' + r.stdout)
    return r.returncode, bdir


def capture(out_path, hard_timeout=300.0, inactivity=45.0):
    subprocess.run(['stty', '-F', '/dev/ttyACM0', '115200', 'cs8', '-cstopb', '-parenb',
                    'raw', '-echo', '-ixon', '-ixoff', 'clocal', 'cread'], check=True)
    fd = os.open('/dev/ttyACM0', os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    t_end = time.monotonic() + 0.3
    while time.monotonic() < t_end:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                os.read(fd, 8192)
            except BlockingIOError:
                pass
    rr = subprocess.run([OPENOCD, '-s', SCRIPTS, '-f', 'board/st_nucleo_l5.cfg',
                         '-c', 'init', '-c', 'reset run', '-c', 'shutdown'],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
    buf = bytearray()
    deadline = time.monotonic() + hard_timeout
    last = time.monotonic()
    reason = 'hard_timeout'
    done_at = None
    while time.monotonic() < deadline:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                data = os.read(fd, 8192)
            except BlockingIOError:
                data = b''
            if data:
                buf.extend(data)
                last = time.monotonic()
        if done_at is None and re.search(rb'(?m)^FAR mean=.*\r?\n', buf[buf.find(BOOT):] if BOOT in buf else b''):
            done_at = time.monotonic()
        if done_at is not None and time.monotonic() - done_at > 1.0:
            reason = 'far_mean'
            break
        if time.monotonic() - last > inactivity:
            reason = 'inactivity_timeout'
            break
    os.close(fd)
    out_path.write_bytes(bytes(buf))
    return rr.returncode, reason


def flash_and_capture(m, hz, b, bdir):
    name = cfg_name(m, hz, b)
    for attempt in (1, 2):
        fr = subprocess.run(['west', 'flash', '-r', 'openocd', '-d', str(bdir)], cwd=REPO,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            timeout=180)
        (LOGS / f'{name}.flash{attempt}.log').write_text(fr.stdout)
        if fr.returncode == 0:
            break
        log(f'{name}: flash attempt {attempt} rc={fr.returncode}')
    if fr.returncode != 0:
        return False, 'flash_failed'
    time.sleep(0.5)
    raw = RAW / f'{name}.bin'
    rrc, reason = capture(raw)
    data = raw.read_bytes()
    sess = data[data.find(BOOT):] if BOOT in data else b''
    banner = (f'SMARM FAR/Energy shuffle={MODES[m]} B={b} |M|=256KiB @0x08040000, '
              f'1 pass/round, NormalTask @{hz} Hz, HMAC IRQ-off (10 rounds).').encode()
    ok = (rrc == 0 and reason == 'far_mean' and sess.count(BOOT) == 1 and banner in sess)
    return ok, f'reset_rc={rrc} reason={reason} boots={sess.count(BOOT)} banner={banner in sess}'


def main():
    for d in (RAW, LOGS, ART, BUILDS):
        d.mkdir(parents=True, exist_ok=True)
    only = sys.argv[1:]
    cfgs = [(m, hz, b) for m in MODES for hz in FREQS for b in BLOCKS]
    if only:
        cfgs = [c for c in cfgs if cfg_name(*c) in only]
    cfgs = [c for c in cfgs if not (RAW / f'{cfg_name(*c)}.done').exists()]
    log(f'sweep start: {len(cfgs)} configs pending')

    q = queue.Queue(maxsize=1)

    def builder():
        for c in cfgs:
            t0 = time.monotonic()
            rc, bdir = build(*c)
            log(f'{cfg_name(*c)}: build rc={rc} ({time.monotonic() - t0:.0f}s)')
            q.put((c, rc, bdir))
        q.put(None)

    threading.Thread(target=builder, daemon=True).start()
    failures = []
    while True:
        item = q.get()
        if item is None:
            break
        c, rc, bdir = item
        name = cfg_name(*c)
        if rc != 0:
            failures.append((name, 'build_failed'))
            log(f'{name}: FAIL build')
            continue
        art = ART / name
        art.mkdir(exist_ok=True)
        hexp = bdir / 'zephyr/tfm_merged.hex'
        shutil.copy2(hexp, art / 'tfm_merged.hex')
        shutil.copy2(bdir / 'zephyr/.config', art / 'zephyr.config')
        (art / 'SHA256SUMS').write_text(
            ''.join(f'{sha(p)}  {p.relative_to(bdir)}\n' for p in (
                hexp, bdir / 'zephyr/zephyr.elf', bdir / 'tfm/bin/tfm_s.elf')))
        t0 = time.monotonic()
        ok, info = flash_and_capture(*c, bdir)
        log(f'{name}: {"OK" if ok else "FAIL"} capture {info} ({time.monotonic() - t0:.0f}s)')
        if ok:
            (RAW / f'{name}.done').write_text(info + '\n')
            shutil.rmtree(bdir, ignore_errors=True)
        else:
            failures.append((name, info))
    log(f'sweep end: failures={len(failures)} {failures}')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
