#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): each thread's CPU time by the halves of an in-run A/B (banjo_renut_ab_target, ab_s = 20).

rex_profile.log has every thread's CPU per report of 10 s, the renut log an "[renut A/B]" line per 10 s with the seconds
of each half in it. The two logs' clocks are joined by the frame rates (the shift at which they agree best), and each
profile report then belongs to the half that filled it. A thread's CPU % of a core is fitted as half + slope * draws a
frame; printed: the mean of each half, the difference at equal draws, its standard error, and the same in ms a frame.

  python -B tools/ab_threads.py SESSION_FOLDER TARGET [--from SECONDS] [--match REGEX]
      SESSION_FOLDER holds renut_NNN.log and rex_profile.log
"""
import argparse
import collections
import glob
import math
import re
import run_log_check  # noqa: E402  (stops on the log of a discarded launch)


def clock(s):
    h, m, sec = s.split(':')
    return int(h) * 3600 + int(m) * 60 + float(sec)


def fit(rows):
    """rows: (on, draws, y). Least squares of y = a + b*on + c*draws: b and its standard error."""
    n = len(rows)
    X = [(1.0, r[0], r[1] / 1000.0) for r in rows]
    y = [r[2] for r in rows]
    A = [[sum(x[i] * x[j] for x in X) for j in range(3)] for i in range(3)]
    v = [sum(x[i] * yy for x, yy in zip(X, y)) for i in range(3)]
    M = [A[i] + [1.0 if i == j else 0.0 for j in range(3)] for i in range(3)]
    for i in range(3):
        p = max(range(i, 3), key=lambda r: abs(M[r][i]))
        M[i], M[p] = M[p], M[i]
        if abs(M[i][i]) < 1e-12:
            return float('nan'), float('nan')
        d = M[i][i]
        M[i] = [z / d for z in M[i]]
        for r in range(3):
            if r != i:
                f = M[r][i]
                M[r] = [z - f * w for z, w in zip(M[r], M[i])]
    inv = [row[3:] for row in M]
    b = [sum(inv[i][j] * v[j] for j in range(3)) for i in range(3)]
    s2 = sum((yy - sum(bb * xx for bb, xx in zip(b, x))) ** 2 for x, yy in zip(X, y)) / max(1, n - 3)
    return b[1], math.sqrt(max(0.0, s2 * inv[1][1]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folder')
    ap.add_argument('target', type=int)
    ap.add_argument('--from', dest='t0', type=float, default=90.0)
    ap.add_argument('--match', default='')
    ap.add_argument('--top', type=int, default=14)
    a = ap.parse_args()
    renut = sorted(glob.glob(a.folder + '/renut_*.log'))[-1]
    run_log_check.check(renut)
    half = r'([0-9.]+) fps, render thread [0-9.]+ ms a frame, GPU [0-9.]+ ms a frame \(([0-9.]+) s\)(?:, CPU [0-9.]+ ms a frame \(all threads\))?(?:, ([0-9.]+) draws a frame)?'
    line = re.compile(r'^\[[0-9-]+ ([0-9:.]+)\].*?\[renut A/B\].*\(target %d[^)]*\): on %s.*?; off %s' % (a.target, half, half))
    first, ab = None, []
    for l in open(renut, encoding='utf-8', errors='replace'):
        m = re.match(r'^\[[0-9-]+ ([0-9:.]+)\]', l)
        if not m:
            continue
        t = clock(m[1])
        if first is None:
            first = t
        m = line.match(l)
        if m:
            on, off = (float(m[2]), float(m[3]), float(m[4] or 0)), (float(m[5]), float(m[6]), float(m[7] or 0))
            s = on[1] + off[1]
            if s <= 0:
                s = 1e-9
            h = on if on[1] > off[1] else off
            ab.append((t - first, h is on, h[1] / s, h[0], h[2]))
    reps, t, gaps = [], 0.0, {}
    for l in open(a.folder + '/rex_profile.log', encoding='utf-8', errors='replace'):
        m = re.match(r'==== ([0-9.]+) s .*?game ([0-9.]+) fps', l)
        if m:
            t += float(m[1])
            reps.append([t, float(m[2]), collections.Counter()])
            continue
        m = re.search(r'client blocks mixed, (\d+) requests without data', l)
        if m and reps:
            gaps[len(reps) - 1] = int(m[1])
            continue
        m = re.match(r'-- thread \d+ "([^"#]*)[^"]*": CPU ([0-9.]+)%', l)
        if m and reps:
            reps[-1][2][m[1].strip()] += float(m[2])
    best = None
    for shift in [x * 0.5 for x in range(2, 17)]:  # the profiler starts 3 to 6 s after the log's first line
        pairs = []
        for r in reps:
            c = min(ab, key=lambda q: abs(q[0] - (r[0] + shift)), default=None)
            if c and abs(c[0] - (r[0] + shift)) < 2.0 and r[1] < 1000:
                pairs.append((r, c))
        if len(pairs) < 0.7 * len(ab):
            continue
        err = sum(abs(p[0][1] - p[1][3]) for p in pairs) / len(pairs)
        if best is None or err < best[0]:
            best = (err, shift, pairs)
    if not best:
        raise SystemExit('the two logs do not join')
    err, shift, pairs = best
    rows = [(r, c) for r, c in pairs if c[0] >= a.t0 and c[2] >= 0.9 and c[4] >= 100]
    print(f'{len(pairs)} reports joined (shift {shift:+.1f} s, mean fps difference {err:.2f}); {len(rows)} used: '
          f'{sum(c[1] for _, c in rows)} on, {sum(not c[1] for _, c in rows)} off')
    late = [sum(gaps.get(reps.index(r), 0) for r, c in rows if bool(c[1]) == on) for on in (True, False)]
    print(f'sound requests without data: {late[0]} in the on reports, {late[1]} in the off reports')
    names = collections.Counter()
    for r, _ in rows:
        names.update(r[2])
    print('%-18s %7s %7s  %16s  %18s' % ('thread', 'on %', 'off %', 'on - off (se)', 'ms a frame (se)'))
    sel = [k for k, _ in names.most_common() if re.search(a.match, k)][:a.top]
    for k in sel + ['all']:
        get = (lambda r: sum(r[2].values())) if k == 'all' else (lambda r, k=k: r[2][k])
        on = [get(r) for r, c in rows if c[1]]
        off = [get(r) for r, c in rows if not c[1]]
        d, se = fit([(1.0 if c[1] else 0.0, c[4], get(r)) for r, c in rows])
        dm, sem = fit([(1.0 if c[1] else 0.0, c[4], get(r) * 10.0 / r[1]) for r, c in rows])
        print('%-18s %7.2f %7.2f  %+8.2f (%5.2f)  %+9.3f (%6.3f)' % (k[:18], sum(on) / max(1, len(on)), sum(off) / max(1, len(off)), d, se, dm, sem))


if __name__ == '__main__':
    main()
