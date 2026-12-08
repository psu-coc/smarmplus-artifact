#!/usr/bin/env python3
"""Synchronized FNB58 + UART energy, B=1024, modes 0/1/2 (ZEPHYR_PORTING_SPEC.md 3.2, 4.3).

Per mode: build + flash the 256 KiB FAR/energy image (1000 Hz dummy task,
DMA guard on, negative test off), wait for that boot to reach 'FAR mean='
so the board sits in the done loop, record >= IDLE_S of idle meter samples,
then OpenOCD reset and capture UART with host-monotonic arrival times until
'FAR mean='. Energy per round is the integral of V*I between the arrival
times of 'Attest_Start round=N' and 'Attest_End round=N' (idle not
subtracted). Usage: run_energy.py [run|analyze|restore]
"""
import csv, hashlib, os, re, select, shutil, subprocess, sys, time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fnb58 import FNB58  # noqa: E402
from _paths import harness_root, openocd_bin, openocd_scripts, zephyr_base  # noqa: E402

REPO = zephyr_base()
APP = 'samples/tfm_integration/smarm_experiment'
BOARD = 'nucleo_l552ze_q/stm32l552xx/ns'
ROOT = harness_root('energy_fnb58')
RAW, LOGS, ART = ROOT / 'raw', ROOT / 'logs', ROOT / 'artifacts'
BUILDS = harness_root('builds')
OPENOCD = openocd_bin()
SCRIPTS = openocd_scripts()
BOOT = b'[INF] Starting bootloader'
MODES = {0: 'original', 1: 'prng', 2: 'fpe'}
B, HZ, IDLE_S = 1024, 1000, 4.0
ERR = re.compile(r'AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|SecureFault|HardFault|'
                 r'FATAL ERROR|>>> ZEPHYR FATAL')


def log(msg):
    line = time.strftime('%H:%M:%S ') + msg
    print(line, flush=True)
    with open(ROOT / 'energy.log', 'a') as f:
        f.write(line + '\n')


def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def name(m):
    return f'energy_mode{m}_{MODES[m]}_b{B}_hz{HZ}'


def banner(m):
    return (f'SMARM FAR/Energy shuffle={MODES[m]} B={B} |M|=256KiB @0x08040000, '
            f'1 pass/round, NormalTask @{HZ} Hz, HMAC IRQ-off (10 rounds).')


def build(m):
    bdir = BUILDS / name(m)
    cmd = ['west', 'build', '-b', BOARD, '-d', str(bdir), '-p', 'always', APP, '--',
           '-DATTEST_NS_256K_REGION=1', f'-DATTEST_SHUFFLE_MODE={m}',
           f'-DATTEST_BLOCK_SIZE={B}', f'-DTARGET_FREQ_HZ={HZ}',
           '-DATTEST_DMA_GUARD=1', '-DATTEST_AUTH_NEG_TEST=0']
    r = subprocess.run(cmd, cwd=REPO, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True, timeout=900)
    (LOGS / f'{name(m)}.build.log').write_text(' '.join(cmd) + '\n' + r.stdout)
    if r.returncode:
        raise RuntimeError(f'{name(m)}: build failed')
    art = ART / name(m)
    art.mkdir(parents=True, exist_ok=True)
    shutil.copy2(bdir / 'zephyr/tfm_merged.hex', art / 'tfm_merged.hex')
    shutil.copy2(bdir / 'zephyr/.config', art / 'zephyr.config')
    (art / 'SHA256SUMS').write_text(''.join(
        f'{sha(bdir / p)}  {p}\n' for p in
        ('zephyr/tfm_merged.hex', 'zephyr/zephyr.elf', 'tfm/bin/tfm_s.elf')))
    return bdir


def flash(bdir, tag):
    for attempt in (1, 2):
        r = subprocess.run(['west', 'flash', '-r', 'openocd', '-d', str(bdir)], cwd=REPO,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           timeout=180)
        (LOGS / f'{tag}.flash{attempt}.log').write_text(r.stdout)
        if r.returncode == 0:
            return
    raise RuntimeError(f'{tag}: flash failed')


def uart_open():
    subprocess.run(['stty', '-F', '/dev/ttyACM0', '115200', 'cs8', '-cstopb', '-parenb',
                    'raw', '-echo', '-ixon', '-ixoff', 'clocal', 'cread'], check=True)
    return os.open('/dev/ttyACM0', os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)


def uart_read(fd, until, timeout, stamps=None):
    """Read until regex `until` matches after the boot marker; record (t, line)."""
    buf, line = bytearray(), bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not select.select([fd], [], [], 0.02)[0]:
            continue
        try:
            data = os.read(fd, 4096)
        except BlockingIOError:
            continue
        t = time.monotonic()
        buf.extend(data)
        if stamps is not None:
            for ch in data:
                if ch == 0x0A:
                    stamps.append((t, line.decode('utf-8', 'replace').rstrip('\r')))
                    line = bytearray()
                else:
                    line.append(ch)
        sess = buf[buf.find(BOOT):] if BOOT in buf else b''
        if re.search(until, sess):
            return bytes(buf), True
    return bytes(buf), False


def reset_board():
    return subprocess.run([OPENOCD, '-s', SCRIPTS, '-f', 'board/st_nucleo_l5.cfg',
                           '-c', 'init', '-c', 'reset run', '-c', 'shutdown'],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          timeout=30).returncode


def wait_done(tag):
    """Warm-up run after flash: reset with the UART already open, wait for FAR mean=.

    `west flash -r` boots the image before the UART is opened, so the banner
    would be missed; an explicit OpenOCD reset after opening the port avoids that.
    """
    fd = uart_open()
    t_drain = time.monotonic() + 0.3
    while time.monotonic() < t_drain:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                os.read(fd, 4096)
            except BlockingIOError:
                pass
    reset_board()
    data, ok = uart_read(fd, rb'(?m)^\.*FAR mean=.*\r?\n', 120.0)
    os.close(fd)
    (RAW / f'{tag}.preflash_uart.bin').write_bytes(data)
    return ok


def measure(m):
    tag = name(m)
    meter = FNB58()
    meter.start()
    t_meter0 = time.monotonic()
    time.sleep(IDLE_S)
    fd = uart_open()
    t_drain = time.monotonic() + 0.3
    while time.monotonic() < t_drain:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                os.read(fd, 4096)
            except BlockingIOError:
                pass
    t_reset = time.monotonic()
    rrc = reset_board()
    stamps = []
    data, ok = uart_read(fd, rb'(?m)^\.*FAR mean=.*\r?\n', 120.0, stamps)
    os.close(fd)
    time.sleep(0.5)
    meter.stop()
    tl = meter.timeline()

    (RAW / f'{tag}.uart.bin').write_bytes(data)
    (RAW / f'{tag}.uart.txt').write_text(data.decode('utf-8', 'replace'), errors='replace')
    with open(RAW / f'{tag}.uart_lines.csv', 'w', newline='') as f:
        w = csv.writer(f, quoting=csv.QUOTE_ALL)
        w.writerow(['t_monotonic_s', 'line'])
        w.writerows((f'{t:.6f}', ''.join(c for c in s if 0x20 <= ord(c) < 0x7F))
                    for t, s in stamps)
    with open(RAW / f'{tag}.fnb58.csv', 'w', newline='') as f:
        w = csv.writer(f)
        w.writerow(['k', 't_monotonic_s', 'V', 'I'])
        w.writerows((k, f'{t:.6f}', f'{v:.5f}', f'{i:.5f}') for k, (t, v, i) in enumerate(tl))
    (RAW / f'{tag}.meta.txt').write_text(
        f't_meter_start={t_meter0:.6f}\nt_reset={t_reset:.6f}\nreset_rc={rrc}\n'
        f'far_mean_seen={ok}\nmeter_period_s={getattr(meter, "period", 0):.7f}\n'
        f'meter_bad_reports={meter.bad}\nsamples={len(tl)}\n')
    return rrc == 0 and ok


def integrate(tl, t0, t1):
    """Energy (J) of sample-and-hold V*I with each sample centred on its timestamp."""
    if len(tl) < 2:
        return 0.0
    dt = (tl[-1][0] - tl[0][0]) / (len(tl) - 1)
    e = 0.0
    for t, v, i in tl:
        lo, hi = max(t - dt / 2, t0), min(t + dt / 2, t1)
        if hi > lo:
            e += v * i * (hi - lo)
    return e


def analyze():
    per_round, per_mode = [], []
    for m in MODES:
        tag = name(m)
        meta = dict(l.split('=', 1) for l in (RAW / f'{tag}.meta.txt').read_text().split())
        t_m0, t_reset = float(meta['t_meter_start']), float(meta['t_reset'])
        tl = [(float(r['t_monotonic_s']), float(r['V']), float(r['I']))
              for r in csv.DictReader(open(RAW / f'{tag}.fnb58.csv'))]
        lines = [(float(r['t_monotonic_s']), r['line'])
                 for r in csv.DictReader(open(RAW / f'{tag}.uart_lines.csv'))]
        data = (RAW / f'{tag}.uart.bin').read_bytes()
        sess = data[data.find(BOOT):].decode('utf-8', 'replace')
        errs = len(ERR.findall(sess))
        boots = sess.count(BOOT.decode())
        has_banner = banner(m) in sess

        idle = [v * i for t, v, i in tl if t_m0 + 0.3 <= t <= t_reset - 0.1]
        idle_mw = 1000 * sum(idle) / len(idle)
        idle_s = (t_reset - 0.1) - (t_m0 + 0.3)

        starts, ends, runtime = {}, {}, {}
        for t, s in lines:
            s2 = s.lstrip('.')
            if mm := re.match(r'Attest_Start round=(\d+)$', s2):
                starts[int(mm[1])] = t
            elif mm := re.match(r'Attest_End round=(\d+)$', s2):
                ends[int(mm[1])] = t
            elif mm := re.match(r'Round (\d+): Runtime=(\d+) ms', s2):
                runtime[int(mm[1])] = int(mm[2])
        rounds = sorted(set(starts) & set(ends))
        energies = []
        for n in rounds:
            t0, t1 = starts[n], ends[n]
            e_mj = 1000 * integrate(tl, t0, t1)
            dur = t1 - t0
            p_mw = e_mj / dur
            energies.append((e_mj, p_mw, dur, runtime.get(n)))
            per_round.append({'mode': m, 'shuffle_mode': MODES[m], 'B': B, 'round': n,
                              'runtime_ms': runtime.get(n, ''),
                              'window_ms': f'{1000 * dur:.1f}',
                              'energy_mJ': f'{e_mj:.3f}', 'mean_power_mW': f'{p_mw:.1f}',
                              'idle_power_mW': f'{idle_mw:.1f}'})
        E = [x[0] for x in energies]
        P = [x[1] for x in energies]
        W = [1000 * x[2] for x in energies]
        R = [x[3] for x in energies if x[3] is not None]
        per_mode.append({
            'mode': m, 'shuffle_mode': MODES[m], 'B': B, 'target_hz': HZ,
            'rounds': len(rounds), 'boots': boots, 'banner_ok': int(has_banner),
            'error_lines': errs,
            'runtime_mean_ms': f'{sum(R) / len(R):.1f}' if R else '',
            'window_mean_ms': f'{sum(W) / len(W):.1f}',
            'mean_power_mW': f'{sum(P) / len(P):.1f}',
            'idle_power_mW': f'{idle_mw:.1f}', 'idle_window_s': f'{idle_s:.2f}',
            'energy_mean_mJ': f'{sum(E) / len(E):.3f}',
            'energy_min_mJ': f'{min(E):.3f}', 'energy_max_mJ': f'{max(E):.3f}',
            'meter_samples': len(tl), 'meter_period_ms': f'{1000 * float(meta["meter_period_s"]):.3f}',
            'uart_sha256': hashlib.sha256(data).hexdigest(),
        })

    for fn, rows in (('authreq_energy_b1024_summary.csv', per_mode),
                     ('authreq_energy_b1024_rounds.csv', per_round)):
        with open(ROOT / fn, 'w', newline='') as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
            w.writeheader()
            w.writerows(rows)
    md = ['| Mode | Runtime mean ms | Mean power mW | Idle power mW | Energy mean / min / max mJ |',
          '|---|---:|---:|---:|---:|']
    for r in per_mode:
        md.append(f"| {r['mode']} {r['shuffle_mode']} | {r['runtime_mean_ms']} | "
                  f"{r['mean_power_mW']} | {r['idle_power_mW']} | {r['energy_mean_mJ']} / "
                  f"{r['energy_min_mJ']} / {r['energy_max_mJ']} |")
    (ROOT / 'authreq_energy_b1024_summary.md').write_text('\n'.join(md) + '\n')
    print('\n'.join(md))
    for r in per_mode:
        print({k: r[k] for k in ('mode', 'rounds', 'boots', 'banner_ok', 'error_lines',
                                 'window_mean_ms', 'idle_window_s', 'meter_samples',
                                 'meter_period_ms')})


def run():
    for d in (RAW, LOGS, ART, BUILDS):
        d.mkdir(parents=True, exist_ok=True)
    for m in MODES:
        tag = name(m)
        t0 = time.monotonic()
        bdir = build(m)
        log(f'{tag}: build ok ({time.monotonic() - t0:.0f}s)')
        flash(bdir, tag)
        if not wait_done(tag):
            raise RuntimeError(f'{tag}: post-flash run did not reach FAR mean')
        log(f'{tag}: board in done loop; measuring')
        ok = measure(m)
        log(f'{tag}: capture {"OK" if ok else "FAIL"}')
        if not ok:
            raise RuntimeError(f'{tag}: capture failed')
        if m != 0:
            shutil.rmtree(bdir, ignore_errors=True)
    analyze()


def restore():
    tag = name(0)
    bdir = BUILDS / tag
    if not (bdir / 'zephyr/tfm_merged.hex').exists():
        bdir = build(0)
    flash(bdir, 'restore_mode0')
    fd = uart_open()
    t_drain = time.monotonic() + 0.3
    while time.monotonic() < t_drain:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                os.read(fd, 4096)
            except BlockingIOError:
                pass
    rrc = reset_board()
    data, ok = uart_read(fd, rb'(?m)^\.*FAR mean=.*\r?\n', 90.0)
    os.close(fd)
    (RAW / 'restore_mode0_b1024_boot.bin').write_bytes(data)
    sess = data[data.find(BOOT):].decode('utf-8', 'replace')
    res = {'reset_rc': rrc, 'far_mean': ok, 'boots': sess.count(BOOT.decode()),
           'banner': banner(0) in sess, 'error_lines': len(ERR.findall(sess)),
           'far_line': next((l for l in sess.splitlines() if 'FAR mean=' in l), '')}
    (ROOT / 'restore_mode0_b1024.txt').write_text(
        ''.join(f'{k}={v}\n' for k, v in res.items()) + f'hex_sha256={sha(bdir / "zephyr/tfm_merged.hex")}\n')
    print(res)
    shutil.rmtree(bdir, ignore_errors=True)


if __name__ == '__main__':
    {'run': run, 'analyze': analyze, 'restore': restore}[sys.argv[1] if len(sys.argv) > 1 else 'run']()
