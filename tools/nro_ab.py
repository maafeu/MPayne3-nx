#!/usr/bin/env python3
# MPayne3-nx (2026-12-11, runs HC_*): two NROs compared over runs alternated in one session (control first), at equal
# draws a frame. For a change with no in-run key (the hot copies are built in place: no run-time switch).
"""Each run's 10 s windows ("[renut] 10.0 s: N game frames (F fps) ...; D draws," lines): frame ms and draws a frame.
Windows under --min-draws draws a frame (menus, loading) are left out. The fit over all runs: frame ms = a + b x draws
+ c x test, least squares (no numpy); c is the test NRO's change at equal draws. Also each run's mean and the windows
of --heavy draws a frame and more.

  python tools/nro_ab.py control:LOG test:LOG control:LOG test:LOG [--min-draws 300] [--heavy 1200]
"""
import argparse
import re
import statistics as st

import run_log_check  # noqa: E402  (stops on the log of a discarded launch)

WIN = re.compile(r'\[renut\] 10\.0 s: (\d+) game frames \(([\d.]+) fps\).*?; (\d+) draws,')


def lstsq(F, Y):
    n = len(F[0])
    M = [[sum(f[i] * f[j] for f in F) for j in range(n)] for i in range(n)]
    v = [sum(f[i] * y for f, y in zip(F, Y)) for i in range(n)]

    def solve(rhs):
        A = [row[:] + [r] for row, r in zip(M, rhs)]
        for i in range(n):
            for j in range(i + 1, n):
                q = A[j][i] / A[i][i]
                for c in range(i, n + 1):
                    A[j][c] -= q * A[i][c]
        x = [0.0] * n
        for i in reversed(range(n)):
            x[i] = (A[i][n] - sum(A[i][c] * x[c] for c in range(i + 1, n))) / A[i][i]
        return x

    x = solve(v)
    res = [y - sum(a * b for a, b in zip(x, f)) for f, y in zip(F, Y)]
    s2 = sum(r * r for r in res) / max(1, len(Y) - n)
    se = [(s2 * solve([1.0 if r == k else 0.0 for r in range(n)])[k]) ** 0.5 for k in range(n)]
    return x, se, s2 ** 0.5


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('runs', nargs='+', help='control:LOG or test:LOG')
    ap.add_argument('--min-draws', type=float, default=300.0)
    ap.add_argument('--heavy', type=float, default=1200.0)
    a = ap.parse_args()
    rows = []
    for spec in a.runs:
        label, path = spec.split(':', 1)
        if label not in ('control', 'test'):
            raise SystemExit('nro_ab: each run is control:LOG or test:LOG')
        run_log_check.check(path)
        n = 0
        for line in open(path, encoding='utf-8', errors='replace'):
            m = WIN.search(line)
            if not m:
                continue
            frames, fps, draws = int(m.group(1)), float(m.group(2)), int(m.group(3))
            if frames <= 0 or fps <= 0:
                continue
            d = draws / frames
            if d < a.min_draws:
                continue
            rows.append({'run': path, 'label': label, 'ms': 1000.0 / fps, 'draws': d})
            n += 1
        sel = [r for r in rows if r['run'] == path]
        if sel:
            print('%-7s %-58s %3d windows: %5.2f fps (mean frame %5.2f ms), %5.0f draws a frame' % (
                label, path[-58:], n, 1000.0 / st.mean(r['ms'] for r in sel), st.mean(r['ms'] for r in sel),
                st.mean(r['draws'] for r in sel)))
    for label in ('control', 'test'):
        for name, lo in (('all', 0.0), ('heavy', a.heavy)):
            sel = [r for r in rows if r['label'] == label and r['draws'] >= lo]
            if sel:
                print('%-7s %-5s %3d windows: %5.2f fps (mean frame %5.2f ms), %5.0f draws a frame' % (
                    label, name, len(sel), 1000.0 / st.mean(r['ms'] for r in sel), st.mean(r['ms'] for r in sel),
                    st.mean(r['draws'] for r in sel)))
    for name, lo in (('all', 0.0), ('heavy', a.heavy)):
        sel = [r for r in rows if r['draws'] >= lo]
        if len(sel) >= 5 and {r['label'] for r in sel} == {'control', 'test'}:
            c, se, sd = lstsq([[1.0, r['draws'], 1.0 if r['label'] == 'test' else 0.0] for r in sel],
                              [r['ms'] for r in sel])
            print('fit %-5s (%3d windows): frame ms = %.2f + %.2f us x draw; test - control %+.2f ms (standard error '
                  '%.2f); residual %.2f ms' % (name, len(sel), c[0], 1000 * c[1], c[2], se[2], sd))


if __name__ == '__main__':
    main()
