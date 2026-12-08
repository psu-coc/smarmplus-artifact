#!/usr/bin/env python3
"""Summarize the 9-cell 1000Hz1000Hz multi-task matrix (ZEPHYR_PORTING_SPEC.md 3.3).

Per task, from formal_dmr.csv: latency = f_us - r_us on ontime rows only;
missed = late + incomplete_miss + instr_lost (+ ledger overflow); censored is
not a miss. Writes authreq_mt1000_summary.csv and authreq_mt1000_summary.md.
"""
import csv, hashlib, re, statistics, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from _paths import ARTIFACT_ROOT, harness_root  # noqa: E402

ROOT = Path(__file__).resolve().parent
_default_raw = ARTIFACT_ROOT / 'logs/zephyr/dmr_1000Hz1000Hz/raw'
RAW = _default_raw if _default_raw.is_dir() else (harness_root('dmr_1000Hz1000Hz') / 'raw')
BOOT = '[INF] Starting bootloader'
MODES = {0: 'original', 1: 'prng', 2: 'fpe'}
BLOCKS = (1024, 2048, 4096)
CPU_HZ = 110_000_000
ERR = re.compile(r'AUTH_FAIL|DMA_GUARD_ABORT|CMSE_FAIL|ATTEST_ERR|SecureFault|HardFault|'
                 r'FATAL ERROR|>>> ZEPHYR FATAL')


def kv(line):
    return dict(re.findall(r'(\S+?)=(-?\w+)', line))


def task_stats(rows, ovf):
    st = {k: 0 for k in ('ontime', 'late', 'incomplete_miss', 'censored', 'instr_lost')}
    lat = []
    for r in rows:
        st[r['status']] += 1
        if r['status'] == 'ontime':
            lat.append(int(r['f_us']) - int(r['r_us']))
    missed = st['late'] + st['incomplete_miss'] + st['instr_lost'] + ovf
    eligible = len(rows) + ovf - st['censored']
    return {
        'n': len(rows), **st, 'ovf': ovf, 'missed': missed,
        'miss_ratio': f'{missed / eligible:.4f}' if eligible else '',
        'lat_med_us': f'{statistics.median(lat):g}' if lat else '',
        'lat_max_us': max(lat) if lat else '',
    }


def parse(path):
    data = path.read_bytes()
    text = data.decode('utf-8', 'replace')
    sess = text[text.find(BOOT):]
    lines = sess.replace('\r', '').split('\n')
    prof = next(l for l in lines if l.startswith('profile=1000Hz1000Hz'))
    p = kv(prof)
    n = kv(next(l for l in lines if l.startswith('sonar_n=')))
    obs = kv(next(l for l in lines if l.startswith('nominal_jobs=')))
    clk = kv(next(l for l in lines if l.startswith('DMR_CLOCK')))
    rin = kv(next(l for l in lines if l.startswith('attest_rounds_in_obs=')))
    rce = kv(next(l for l in lines if l.startswith('attest_rc_errors=')))
    b, e = lines.index('BEGIN formal_dmr.csv'), lines.index('END formal_dmr.csv')
    rows = list(csv.DictReader(lines[b + 1:e]))
    return {
        'raw': path.name, 'raw_sha256': hashlib.sha256(data).hexdigest(),
        'boots': sess.count(BOOT) if sess else 0,
        'error_lines': len(ERR.findall(sess)),
        'attest_rc_errors': int(rce['attest_rc_errors']),
        'done': '=== PHASE3 DMR done profile=1000Hz1000Hz run=wall15. Idle. ===' in sess,
        'p': p, 'n': n, 'obs': obs, 'clk': clk,
        'rounds_in_obs': int(rin['attest_rounds_in_obs']),
        'sonar': task_stats([r for r in rows if r['task'] == 'sonar'], int(n['sonar_ovf'])),
        'wheel': task_stats([r for r in rows if r['task'] == 'wheel'], int(n['wheel_ovf'])),
    }


def main():
    out = []
    for m, name in MODES.items():
        for b in BLOCKS:
            cell = f'mt1000_mode{m}_{name}_b{b}'
            r = parse(RAW / f'{cell}.bin')
            assert r['p']['shuffle_mode'] == name and int(r['p']['B']) == b
            assert r['p']['|M|'] == '0x40000'
            row = {'cell': cell, 'mode': m, 'shuffle_mode': name, 'B': b,
                   'M_bytes': '0x40000', 'boots': r['boots'], 'dmr_done': int(r['done']),
                   'error_lines': r['error_lines'], 'attest_rc_errors': r['attest_rc_errors']}
            for t in ('sonar', 'wheel'):
                for k, v in r[t].items():
                    row[f'{t}_{k}'] = v
            tdis_avg = int(r['p']['tdis_avg'])
            tdis_max = int(r['p']['tdis_max'])
            row.update({
                'attest_rounds': int(r['p']['attest_rounds']),
                'attest_rounds_in_obs': r['rounds_in_obs'],
                'rounds_at_stop': int(r['p']['rounds_at_stop']),
                'rounds_boundary': int(r['p']['rounds_boundary']),
                'attest_incomplete': int(r['p']['incomplete']),
                'tdis_avg_cycles': tdis_avg, 'tdis_avg_us': f'{tdis_avg * 1e6 / CPU_HZ:.1f}',
                'tdis_max_cycles': tdis_max, 'tdis_max_us': f'{tdis_max * 1e6 / CPU_HZ:.1f}',
                'last_round_ms': int(r['p']['last_round_ms']),
                'tick_delta_obs': int(r['obs']['tick_delta']),
                'continuity_err_us': int(r['clk']['continuity_err_us']),
                'raw': r['raw'], 'raw_sha256': r['raw_sha256'],
            })
            out.append(row)

    csv_path = ROOT / 'authreq_mt1000_summary.csv'
    with open(csv_path, 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(out[0].keys()))
        w.writeheader()
        w.writerows(out)

    md = ['| Mode | B | Sonar ontime | Sonar missed | Sonar median (µs) | Sonar max (µs) | '
          'Wheel ontime | Wheel missed | Wheel median (µs) | Wheel max (µs) | '
          'Attest rounds | t_disabled avg (µs) |',
          '|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|']
    for r in out:
        md.append(f"| {r['mode']} {r['shuffle_mode']} | {r['B']} | "
                  f"{r['sonar_ontime']} | {r['sonar_missed']} | {r['sonar_lat_med_us'] or '-'} | "
                  f"{r['sonar_lat_max_us'] or '-'} | {r['wheel_ontime']} | {r['wheel_missed']} | "
                  f"{r['wheel_lat_med_us'] or '-'} | {r['wheel_lat_max_us'] or '-'} | "
                  f"{r['attest_rounds']} | {r['tdis_avg_us']} |")
    (ROOT / 'authreq_mt1000_summary.md').write_text('\n'.join(md) + '\n')
    print('\n'.join(md))
    print()
    for r in out:
        print(f"{r['cell']}: boots={r['boots']} done={r['dmr_done']} err_lines={r['error_lines']} "
              f"rc_err={r['attest_rc_errors']} sonar n/cens/late/inc={r['sonar_n']}/"
              f"{r['sonar_censored']}/{r['sonar_late']}/{r['sonar_incomplete_miss']} "
              f"ratio={r['sonar_miss_ratio']} wheel n/cens/late/inc={r['wheel_n']}/"
              f"{r['wheel_censored']}/{r['wheel_late']}/{r['wheel_incomplete_miss']} "
              f"ratio={r['wheel_miss_ratio']} in_obs={r['attest_rounds_in_obs']} "
              f"tick_delta={r['tick_delta_obs']} cont_err={r['continuity_err_us']} "
              f"tdis_max={r['tdis_max_us']}us last_ms={r['last_round_ms']}")


if __name__ == '__main__':
    main()
