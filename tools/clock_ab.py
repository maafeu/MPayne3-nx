#!/usr/bin/env python3
# MPayne3-nx (2026-12-11, run CK_ab): a CPU clock switched during one run, compared at equal draws.
# 2026-12-12 (run GK_ab): --clock gpu sorts the windows by the GPU clock instead; --only-cpu MHZ keeps only the reports
# at that CPU clock (run GK_ab2: one put of the clock file was read half-written and the clock tool fell back to its
# defaults, CPU 1020 MHz, for 40 s).
"""A CPU (or GPU) clock switched during one run: each 10 s window by the clock it ran at, compared at equal draws.

  python tools/clock_ab.py RENUT_LOG REX_PROFILE [--min-draws N] [--k OFFSET] [--clock cpu|gpu] [--only-cpu MHZ] [-v]
The profile's reports carry the clock ("clocks: CPU ... MHz") and the SoC temperature; the renut log's A/B lines
(any target) carry each 10 s window's fps and draws. A report is kept when the report before it ran at the same
clock (the whole window at that clock); the two are lined up by their fps.
"""
import re
import statistics as st
import sys

log, prof = sys.argv[1], sys.argv[2]
min_draws = float(sys.argv[sys.argv.index('--min-draws') + 1]) if '--min-draws' in sys.argv else 300.0
KEY = sys.argv[sys.argv.index('--clock') + 1] if '--clock' in sys.argv else 'cpu'
assert KEY in ('cpu', 'gpu'), '--clock cpu or gpu'
ONLY_CPU = float(sys.argv[sys.argv.index('--only-cpu') + 1]) if '--only-cpu' in sys.argv else None

H = re.compile(r'(on|off) ([0-9.]+) fps, render thread ([0-9.]+) ms a frame, GPU ([0-9.]+) ms a frame \(([0-9.]+) s\)'
               r'(?:, CPU [0-9.]+ ms a frame \(all threads\))?(?:, ([0-9.]+) draws a frame)?')
win = []
for line in open(log, encoding='utf-8', errors='replace'):
    if '[renut A/B]' not in line:
        continue
    w = None
    for m in H.finditer(line):
        if float(m.group(5)) >= 9.5 and m.group(6):
            w = (float(m.group(2)), float(m.group(3)), float(m.group(4)), float(m.group(6)))
    win.append(w)

reps = []
cur = None
for line in open(prof, encoding='utf-8', errors='replace'):
    if line.startswith('==== '):
        m = re.search(r'game ([0-9.]+) fps', line)
        cur = {'fps': float(m.group(1)) if m else 0.0, 'cpu': None, 'gpu': None, 'soc': None, 'main': None}
        reps.append(cur)
        continue
    m = re.search(r'clocks: CPU ([0-9.]+) MHz, GPU ([0-9.]+) MHz.*SoC ([0-9.]+) C', line)
    if m and cur is not None and cur['cpu'] is None:
        cur['cpu'], cur['gpu'], cur['soc'] = float(m.group(1)), float(m.group(2)), float(m.group(3))
    m = re.match(r'^-- thread \d+ "Main XThread[^"]*": CPU ([0-9.]+)%', line)
    if m and cur is not None:
        cur['main'] = float(m.group(1))


def err(k):
    # windows of play only (the loading windows' fps swing within a window and mislead the match)
    d = [abs(reps[i + k]['fps'] - w[0]) for i, w in enumerate(win)
         if w and w[3] >= min_draws and 0 <= i + k < len(reps) and reps[i + k]['fps'] < 100]
    return st.median(d) if d else 1e9


for kk in range(-2, 3):
    print('  offset %+d: median fps gap %.2f' % (kk, err(kk)))
k = int(sys.argv[sys.argv.index('--k') + 1]) if '--k' in sys.argv else min(range(-3, 4), key=err)
print('profile report = log window + %d (mean fps gap %.2f)' % (k, err(k)))
rows = []
for i, w in enumerate(win):
    j = i + k
    if not w or not (1 <= j < len(reps)):
        continue
    r, p = reps[j], reps[j - 1]
    clean = r[KEY] is not None and r[KEY] == p[KEY]
    if ONLY_CPU is not None and not (r['cpu'] == ONLY_CPU and p['cpu'] == ONLY_CPU):
        clean = False
    rows.append((r[KEY], clean, w, r))
print('clock per window: ' + ' '.join('%d%s' % (x[0] or 0, '' if x[1] else '*') for x in rows) + '   (* mixed, left out)')

play = [x for x in rows if x[1] and x[2][3] >= min_draws]


def lstsq(F, Y):
    n = len(F[0])
    A = [[sum(f[a] * f[b] for f in F) for b in range(n)] + [sum(f[a] * y for f, y in zip(F, Y))] for a in range(n)]
    inv = [[1.0 if a == b else 0.0 for b in range(n)] for a in range(n)]
    for c in range(n):
        piv = max(range(c, n), key=lambda q: abs(A[q][c]))
        A[c], A[piv], inv[c], inv[piv] = A[piv], A[c], inv[piv], inv[c]
        d = A[c][c]
        A[c] = [v / d for v in A[c]]
        inv[c] = [v / d for v in inv[c]]
        for q in range(n):
            if q != c:
                f = A[q][c]
                A[q] = [a - f * b for a, b in zip(A[q], A[c])]
                inv[q] = [a - f * b for a, b in zip(inv[q], inv[c])]
    return [A[a][n] for a in range(n)], inv


clocks = sorted(set(x[0] for x in play))
if len(clocks) == 2:
    lo, hi = clocks
    F = [[1.0, x[2][3], 1.0 if x[0] == hi else 0.0] for x in play]
    Y = [1000.0 / x[2][0] for x in play]
    c, inv = lstsq(F, Y)
    res = [y - sum(a * b for a, b in zip(f, c)) for f, y in zip(F, Y)]
    se = (sum(v * v for v in res) / (len(Y) - 3) * inv[2][2]) ** 0.5
    print('%d windows: at equal draws %d MHz - %d MHz = %+.2f ms a frame (se %.2f); slope %.4f ms a draw' % (
        len(Y), hi, lo, c[2], se, c[1]))
    for d in (600, 900, 1200, 1400):
        a, b = c[0] + c[1] * d, c[0] + c[1] * d + c[2]
        print('  at %4d draws: %d MHz %.2f ms (%.1f fps), %d MHz %.2f ms (%.1f fps), %+.1f %% fps' % (
            d, lo, a, 1000 / a, hi, b, 1000 / b, 100 * (a / b - 1)))
for clk in clocks:
    s = [x for x in play if x[0] == clk]
    mains = [x[3]['main'] / 100 * 1000 / x[2][0] for x in s if x[3]['main'] is not None]
    print('%d MHz: %2d windows, fps %.2f (harmonic), draws %.0f, render %.2f ms, GPU %.2f ms, main thread %.2f ms a frame, SoC %.1f-%.1f C' % (
        clk, len(s), len(s) / sum(1 / x[2][0] for x in s), st.mean(x[2][3] for x in s), st.mean(x[2][1] for x in s),
        st.mean(x[2][2] for x in s), st.mean(mains) if mains else 0, min(x[3]['soc'] for x in s), max(x[3]['soc'] for x in s)))
if '-v' in sys.argv:
    for x in rows:
        print('%6s %s fps %5.1f draws %5.0f GPU %5.2f render %5.2f SoC %s' % (x[0], 'clean' if x[1] else 'mixed', x[2][0], x[2][3], x[2][2], x[2][1], x[3]['soc']))
