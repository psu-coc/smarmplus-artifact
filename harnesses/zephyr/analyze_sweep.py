#!/usr/bin/env python3
"""Summarise raw/*.bin per ZEPHYR_PORTING_SPEC.md section 3.1.

expected_float    = runtime_ms * freq_hz / 1000
expected_floor    = floor(expected_float)          (firmware integer expected)
far_floor_clamped = min(1, actual / expected_floor); 1 if expected_floor == 0
far_pooled        = min(1, sum(actual) / sum(expected_float))   (cross-check)
"""
import csv, math, re, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _paths import ARTIFACT_ROOT, harness_root  # noqa: E402

# Prefer finalized artifact logs; fall back to a local harness workdir.
_default_raw = ARTIFACT_ROOT / 'logs/zephyr/far/raw'
_default_sum = ARTIFACT_ROOT / 'logs/zephyr/far/summary'
ROOT = harness_root('far')
RAW = _default_raw if _default_raw.is_dir() else (ROOT / 'raw')
SUM = _default_sum if _default_sum.is_dir() else (ROOT / 'summary')
BOOT = b'[INF] Starting bootloader'
MODES = {0: 'original', 1: 'prng', 2: 'fpe'}
FREQS = (10, 100, 1000)
BLOCKS = (64, 128, 256, 512, 1024, 2048, 4096)
ERR_TAGS = ('AUTH_FAIL', 'DMA_GUARD_ABORT', 'CMSE_FAIL', 'ATTEST_ERR')
CPU_MHZ = 110.0

ROUND_RE = re.compile(r'^\.*Round (\d+): Runtime=(\d+) ms, NS=(\d+)/(\d+) activations, '
                      r'FAR=(\S+)$')
TDIS_RE = re.compile(r'^\.*t_disabled avg=(\d+) cy \([^)]*\), max=(\d+) cy \([^)]*\)$')
FARM_RE = re.compile(r'^\.*FAR mean=(\d+\.\d{4}), min=(\d+\.\d{4}), max=(\d+\.\d{4})$')
MEAN_RE = re.compile(r'^\.*Mean: (\d+) ms$')


def parse(path, m, hz, b):
    data = path.read_bytes()
    sess = data[data.find(BOOT):] if BOOT in data else b''
    text = sess.decode('ascii', errors='replace')
    lines = [ln.rstrip('\r') for ln in text.split('\n')]
    banner = (f'SMARM FAR/Energy shuffle={MODES[m]} B={b} |M|=256KiB @0x08040000, '
              f'1 pass/round, NormalTask @{hz} Hz, HMAC IRQ-off (10 rounds).')
    rounds, tdis = [], []
    far_fw = fw_mean_ms = None
    for ln in lines:
        if (r := ROUND_RE.match(ln)):
            rounds.append(tuple(int(x) for x in r.groups()[:4]))
        elif (r := TDIS_RE.match(ln)):
            tdis.append((int(r.group(1)), int(r.group(2))))
        elif (r := FARM_RE.match(ln)):
            far_fw = r.group(1)
        elif (r := MEAN_RE.match(ln)):
            fw_mean_ms = int(r.group(1))
    errors = sum(text.count(t) for t in ERR_TAGS)
    per_round, ffc = [], []
    sum_act = sum_expf = 0.0
    for (n, rt, act, exp_fw) in rounds:
        exp_float = rt * hz / 1000.0
        exp_floor = math.floor(exp_float)
        v = 1.0 if exp_floor == 0 else min(1.0, act / exp_floor)
        ffc.append(v)
        sum_act += act
        sum_expf += exp_float
        per_round.append(dict(round=n, runtime_ms=rt, actual=act, expected_fw=exp_fw,
                              expected_float=exp_float, expected_floor=exp_floor,
                              far_floor_clamped=v, floor_matches_fw=int(exp_floor == exp_fw)))
    rts = [r[1] for r in rounds]
    row = dict(
        mode=m, mode_name=MODES[m], freq_hz=hz, block=b,
        rounds=len(rounds), tdis_lines=len(tdis),
        banner_ok=int(banner in text), boots=sess.count(BOOT),
        error_lines=errors,
        runtime_mean_ms=sum(rts) / len(rts) if rts else '',
        runtime_min_ms=min(rts) if rts else '', runtime_max_ms=max(rts) if rts else '',
        fw_mean_ms=fw_mean_ms if fw_mean_ms is not None else '',
        t_disabled_avg_cy=sum(a for a, _ in tdis) / len(tdis) if tdis else '',
        t_disabled_avg_us=(sum(a for a, _ in tdis) / len(tdis)) / CPU_MHZ if tdis else '',
        t_disabled_max_cy=max(x for _, x in tdis) if tdis else '',
        t_disabled_max_us=max(x for _, x in tdis) / CPU_MHZ if tdis else '',
        far_floor_clamped_mean=sum(ffc) / len(ffc) if ffc else '',
        far_pooled=min(1.0, sum_act / sum_expf) if sum_expf > 0 else 1.0,
        far_fw_mean=far_fw or '',
        floor_matches_fw=int(all(p['floor_matches_fw'] for p in per_round)) if per_round else 0,
    )
    return row, per_round


def fmt(v, nd):
    return '' if v == '' else f'{v:.{nd}f}'


def main():
    SUM.mkdir(exist_ok=True)
    rows, missing = [], []
    with open(SUM / 'authreq_256k_sweep_rounds.csv', 'w', newline='') as fr:
        wr = None
        for m in MODES:
            for hz in FREQS:
                for b in BLOCKS:
                    p = RAW / f'mode{m}_{MODES[m]}_hz{hz}_b{b}.bin'
                    if not p.exists():
                        missing.append(p.name)
                        continue
                    row, pr = parse(p, m, hz, b)
                    rows.append(row)
                    for r in pr:
                        r = dict(mode=m, freq_hz=hz, block=b, **r)
                        if wr is None:
                            wr = csv.DictWriter(fr, fieldnames=list(r))
                            wr.writeheader()
                        wr.writerow(r)
    with open(SUM / 'authreq_256k_sweep_summary.csv', 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)

    bad = [r for r in rows if r['rounds'] != 10 or r['tdis_lines'] != 10 or not r['banner_ok']
           or r['boots'] != 1 or r['error_lines'] != 0 or not r['floor_matches_fw']]
    total_err = sum(r['error_lines'] for r in rows)
    idx = {(r['mode'], r['freq_hz'], r['block']): r for r in rows}

    def table(hz, key, nd, title):
        out = [f'### {title} @ {hz} Hz', '',
               '| Mode | ' + ' | '.join(str(b) for b in BLOCKS) + ' |',
               '|---|' + '---:|' * len(BLOCKS)]
        for m in MODES:
            cells = [fmt(idx[(m, hz, b)][key], nd) if (m, hz, b) in idx else 'n/a'
                     for b in BLOCKS]
            out.append(f'| {MODES[m]} | ' + ' | '.join(cells) + ' |')
        return '\n'.join(out) + '\n'

    md = [f'# AuthReq 256 KiB single-task FAR sweep (Zephyr + TF-M)', '',
          f'configs parsed: {len(rows)}/63, missing: {len(missing)}, '
          f'error lines total: {total_err}, configs failing checks: {len(bad)}', '']
    for hz in FREQS:
        md.append(table(hz, 'far_floor_clamped_mean', 4, 'far_floor_clamped mean'))
    for hz in FREQS:
        md.append(table(hz, 'runtime_mean_ms', 1, 'Runtime mean (ms)'))
    md.append(table(1000, 't_disabled_avg_us', 1, 't_disabled avg (us)'))
    (SUM / 'authreq_256k_far_floor_clamped_mean.md').write_text('\n'.join(md))
    print('\n'.join(md))
    if missing:
        print('MISSING:', missing)
    for r in bad:
        print('CHECK_FAIL:', {k: r[k] for k in ('mode', 'freq_hz', 'block', 'rounds',
                                                 'tdis_lines', 'banner_ok', 'boots',
                                                 'error_lines', 'floor_matches_fw')})


if __name__ == '__main__':
    main()
