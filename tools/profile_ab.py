#!/usr/bin/env python3
# MPayne3-nx (2026-12-11, runs HC_*): two NROs' threads compared at equal draws, from the console's stack profile.
"""Each run folder holds logs/rex/rex_profile.log (10 s reports: "==== T s | mode: M | game F fps | CPU total N%", then
"-- thread ID "name": CPU X%") and logs/renut_*.log ("[renut] 10.0 s: N game frames (F fps) ...; D draws," lines). The
two series are lined up by the offset (in whole windows) that best matches their fps; each report then gives each
thread's running ms a frame (CPU % x 10 / fps) at that window's draws a frame. Reports before --from-report (start-up,
menus) and windows under --min-draws are left out. The fit over all runs, per thread: ms a frame = a + b x draws + c x
test; c is the test NRO's change at equal draws (tools/nro_ab.py fits the frame the same way from the renut logs).

  python tools/profile_ab.py control:RUN_DIR test:RUN_DIR control:RUN_DIR test:RUN_DIR [--heavy 1200]
"""
import argparse
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from nro_ab import lstsq  # noqa: E402

WIN = re.compile(r'\[renut\] 10\.0 s: (\d+) game frames \(([\d.]+) fps\).*?; (\d+) draws,')
REPORT = re.compile(r'^==== ([0-9.]+) s \| mode: (\w+) \| game ([0-9.]+) fps \| CPU total (\d+)%')
THREAD = re.compile(r'^-- thread \d+ "([^"]*)": CPU ([0-9.]+)%')
# The busiest thread of each kind (a report lists its threads busiest first): the game's main thread, the game's D3D
# thread (the busiest of the XT@82C65A78 threads), Renut's render thread.
KINDS = (('main thread', lambda n: n.startswith('Main XThread')), ('D3D thread', lambda n: n.startswith('XT@82C65A78')),
         ('render thread', lambda n: n == 'renut render'))


def profile(path):
    out, cur = [], None
    for line in open(path, encoding='utf-8', errors='replace'):
        m = REPORT.match(line)
        if m:
            cur = {'fps': float(m.group(3)), 'cpu': int(m.group(4)), 'th': {}}
            out.append(cur)
            continue
        m = THREAD.match(line)
        if m and cur is not None:
            for kind, match in KINDS:
                if match(m.group(1)) and kind not in cur['th']:
                    cur['th'][kind] = float(m.group(2))
    return out


def windows(path):
    out = []
    for line in open(path, encoding='utf-8', errors='replace'):
        m = WIN.search(line)
        if m:
            out.append((float(m.group(2)), int(m.group(3)) / max(1, int(m.group(1)))))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('runs', nargs='+', help='control:RUN_DIR or test:RUN_DIR')
    ap.add_argument('--from-report', type=int, default=7)
    ap.add_argument('--min-draws', type=float, default=300.0)
    ap.add_argument('--heavy', type=float, default=1200.0)
    a = ap.parse_args()
    rows = []
    for spec in a.runs:
        label, run = spec.split(':', 1)
        logs = sorted(glob.glob(os.path.join(run, 'logs', 'renut_*.log')))
        if label not in ('control', 'test') or not logs:
            raise SystemExit('profile_ab: each run is control:RUN_DIR or test:RUN_DIR, with logs/renut_*.log')
        reports, wins = profile(os.path.join(run, 'logs', 'rex', 'rex_profile.log')), windows(logs[-1])
        best = None
        for off in range(-20, 21):
            pairs = [(reports[i], wins[i + off]) for i in range(a.from_report, len(reports))
                     if 0 <= i + off < len(wins) and reports[i]['fps'] > 5]
            if len(pairs) >= 20:
                err = sum(abs(p['fps'] - w[0]) for p, w in pairs) / len(pairs)
                if best is None or err < best[0]:
                    best = (err, off, pairs)
        if best is None:
            raise SystemExit('profile_ab: %s: the profile and the log do not line up' % run)
        err, off, pairs = best
        print('%-7s %-40s offset %+d windows, mean |fps difference| %.2f, %d reports' % (label, run[-40:], off, err,
                                                                                        len(pairs)))
        for p, w in pairs:
            if w[1] >= a.min_draws:
                ms = {k: p['th'].get(k, 0.0) * 10.0 / p['fps'] for k, _ in KINDS}
                ms['all threads (CPU total)'] = p['cpu'] * 10.0 / p['fps']
                ms['frame'] = 1000.0 / p['fps']
                rows.append((label, w[1], ms))
    for kind in [k for k, _ in KINDS] + ['all threads (CPU total)', 'frame']:
        for name, lo in (('all', 0.0), ('heavy', a.heavy)):
            sel = [r for r in rows if r[1] >= lo]
            if len(sel) < 5 or {r[0] for r in sel} != {'control', 'test'}:
                continue
            c, se, _ = lstsq([[1.0, r[1], 1.0 if r[0] == 'test' else 0.0] for r in sel], [r[2][kind] for r in sel])
            print('%-24s %-5s %3d reports: ms a frame = %.2f + %.2f us x draw; test - control %+.2f ms (standard '
                  'error %.2f)' % (kind, name, len(sel), c[0], 1000 * c[1], c[2], se[2]))


if __name__ == '__main__':
    main()
