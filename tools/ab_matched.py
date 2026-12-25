#!/usr/bin/env python3
# MPayne3-nx (2026-12-11): runs NY_ab and OC_ab. The in-run A/B halves of moving play compared at equal draws.
"""On/off halves of an in-run A/B compared at matched draws (10 s samples of moving play, least squares per half).
  python tools/ab_matched.py LOG TARGET   (the renut log, the target number)
"""
import re, statistics as st, sys
import run_log_check  # noqa: E402  (stops on the log of a discarded launch)
L, T = sys.argv[1], sys.argv[2]
run_log_check.check(L)
H = re.compile(r'(on|off) ([0-9.]+) fps, render thread ([0-9.]+) ms a frame, GPU ([0-9.]+) ms a frame \(10 s\)(?:, CPU ([0-9.]+) ms a frame \(all threads\))?(?:, ([0-9.]+) draws a frame)?')
rows = []
for line in open(L, encoding='utf-8', errors='replace'):
    if '[renut A/B]' not in line or ('target %s)' % T) not in line: continue
    for m in H.finditer(line):
        half, fps, r, g, cpu, d = m.groups()
        if d is None or float(fps) <= 0: continue
        rows.append((half, float(fps), float(r), float(g), float(d)))
held_d = max(set(round(x[4]) for x in rows), key=lambda v: sum(1 for x in rows if round(x[4]) == v))
moving = [x for x in rows if x[4] >= 300 and abs(x[4] - held_d) > 2]
held = [x for x in rows if abs(x[4] - held_d) <= 2]
print('%d samples; moving %d; held at %d draws: %d' % (len(rows), len(moving), held_d, len(held)))
def fit(s):
    xs = [x[4] for x in s]; ys = [1000 / x[1] for x in s]
    mx, my = st.mean(xs), st.mean(ys)
    b = sum((a - mx) * (c - my) for a, c in zip(xs, ys)) / sum((a - mx) ** 2 for a in xs)
    res = st.pstdev([c - (my + b * (a - mx)) for a, c in zip(xs, ys)])
    return my - b * mx, b, res
for h in ('on', 'off'):
    s = [x for x in moving if x[0] == h]
    a, b, res = fit(s)
    gs = [x for x in s]
    print('%-3s n=%2d mean draws %4.0f  frame = %.2f + %.4f*draws (resid %.2f): at 600 %.2f, 900 %.2f, 1200 %.2f, 1400 %.2f ms | GPU %.2f ms' % (
        h, len(s), st.mean(x[4] for x in s), a, b, res, a + b * 600, a + b * 900, a + b * 1200, a + b * 1400, st.mean(x[3] for x in s)))
# a common slope: frame = a_half + b*draws, the halves' offset with its standard error
xs = [x[4] for x in moving]; ys = [1000 / x[1] for x in moving]; on = [1.0 if x[0] == 'on' else 0.0 for x in moving]
n = len(xs)
# solve normal equations for y = c0 + c1*x + c2*on
import itertools
S = [[0.0] * 3 for _ in range(3)]; V = [0.0] * 3
for x, y, o in zip(xs, ys, on):
    f = (1.0, x, o)
    for i in range(3):
        V[i] += f[i] * y
        for j in range(3): S[i][j] += f[i] * f[j]
def solve(A, b):
    A = [r[:] + [b[i]] for i, r in enumerate(A)]
    for c in range(3):
        p = max(range(c, 3), key=lambda r: abs(A[r][c])); A[c], A[p] = A[p], A[c]
        for r in range(3):
            if r != c:
                f = A[r][c] / A[c][c]
                A[r] = [a - f * b2 for a, b2 in zip(A[r], A[c])]
    return [A[i][3] / A[i][i] for i in range(3)]
c = solve(S, V)
res = [y - (c[0] + c[1] * x + c[2] * o) for x, y, o in zip(xs, ys, on)]
s2 = sum(r * r for r in res) / (n - 3)
# variance of c2: s2 * inv(S)[2][2]
def inv(A):
    out = []
    for k in range(3):
        e = [1.0 if i == k else 0.0 for i in range(3)]
        out.append(solve(A, e))
    return [[out[j][i] for j in range(3)] for i in range(3)]
se = (s2 * inv(S)[2][2]) ** 0.5
print('common slope %.4f ms/draw: on - off = %+.2f ms a frame (se %.2f) at equal draws' % (c[1], c[2], se))
for h in ('on', 'off'):
    s = [x for x in held if x[0] == h]
    if s: print('held %-3s n=%d fps %.2f GPU %.2f' % (h, len(s), 1000 / st.mean(1000 / x[1] for x in s), st.mean(x[3] for x in s)))
