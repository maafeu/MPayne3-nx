#!/usr/bin/env python3
# MPayne3-nx (2026-12-11, run SC_ab): the small-shadow cull's in-run A/B (target 44) at equal draws before the cull.
"""The shadow cull's A/B windows with the draws before the cull (drawn + skipped), compared at equal submitted draws.
  python tools/cull_ab.py LOG [-v]   (the renut log; -v lists every window)
"""
import re, statistics as st, sys
H = re.compile(r'(on|off) ([0-9.]+) fps, render thread ([0-9.]+) ms a frame, GPU ([0-9.]+) ms a frame \(([0-9.]+) s\)(?:, CPU ([0-9.]+) ms a frame \(all threads\))?(?:, ([0-9.]+) draws a frame)?')
S = re.compile(r'shadow casters skipped \(banjo_renut_shadow_cull_indices \d+\): (\d+) draws')
rows = []; skipped = None
for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
    m = S.search(line)
    if m: skipped = int(m.group(1)); continue
    if '[renut A/B]' not in line or 'target 44)' not in line: continue
    for m in H.finditer(line):
        half, fps, r, g, secs, cpu, d = m.groups()
        if float(secs) < 9.5 or d is None: continue
        fps = float(fps); d = float(d)
        sub = d + ((skipped or 0) / (fps * 10.0) if half == 'on' else 0.0)
        rows.append((half, fps, float(r), float(g), d, sub, float(cpu or 0)))
    skipped = None
if '-v' in sys.argv:
  for x in rows: print('%-3s %5.1f fps  render %5.2f  GPU %5.2f  drawn %5.0f  submitted %5.0f  CPU %5.1f' % x)
mv = [x for x in rows if x[5] >= 300]
def lstsq(F, Y):
    k = len(F[0]); A = [[sum(f[i] * f[j] for f in F) for j in range(k)] + [sum(f[i] * y for f, y in zip(F, Y))] for i in range(k)]
    inv = [[1.0 if i == j else 0.0 for j in range(k)] for i in range(k)]
    for c in range(k):
        p = max(range(c, k), key=lambda r: abs(A[r][c])); A[c], A[p] = A[p], A[c]; inv[c], inv[p] = inv[p], inv[c]
        piv = A[c][c]; A[c] = [a / piv for a in A[c]]; inv[c] = [a / piv for a in inv[c]]
        for r in range(k):
            if r != c:
                f = A[r][c]; A[r] = [a - f * b for a, b in zip(A[r], A[c])]; inv[r] = [a - f * b for a, b in zip(inv[r], inv[c])]
    return [A[i][k] for i in range(k)], inv
def offset(sel, cols, label):
    F = [[1.0] + [x[c] for c in cols] + [1.0 if x[0] == 'on' else 0.0] for x in sel]; Y = [1000 / x[1] for x in sel]
    c, inv = lstsq(F, Y)
    r = [y - sum(a * b for a, b in zip(f, c)) for f, y in zip(F, Y)]
    s2 = sum(v * v for v in r) / (len(Y) - len(c)); se = (s2 * inv[-1][-1]) ** 0.5
    print('%s: on - off = %+.2f ms a frame (se %.2f), %d windows' % (label, c[-1], se, len(Y)))
offset(mv, [5], 'play, at equal submitted draws')
play = [x for x in mv if not (1560 <= x[5] <= 1580)]
offset(play, [5], 'moving play only (the held end left out), at equal submitted draws')
for h in ('on', 'off'):
    for name, sel in (('moving', play), ('held', [x for x in mv if 1560 <= x[5] <= 1580])):
        s = [x for x in sel if x[0] == h]
        if s: print('%-3s %-6s n=%2d  fps %.2f  submitted %4.0f drawn %4.0f  render %.2f ms  GPU %.2f ms  CPU %.1f ms' % (h, name, len(s), 1000 / st.mean(1000 / x[1] for x in s), st.mean(x[5] for x in s), st.mean(x[4] for x in s), st.mean(x[2] for x in s), st.mean(x[3] for x in s), st.mean([x[6] for x in s if x[6] > 0] or [0])))
