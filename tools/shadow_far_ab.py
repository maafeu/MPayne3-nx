#!/usr/bin/env python3
# MPayne3-nx (2026-12-11, run SF_ab): the shadow cascades' far end (mpayne3_shadow_far_m), in-run A/B target 995.
"""The A/B's 10 s windows with each window's shadow-map draws (renut_gpu_profile's "draws 800x800 depth"), compared at
equal draws outside the shadow map (the scene's load, which the key does not change).

  python tools/shadow_far_ab.py LOG [--target 995] [--lag 5] [-v]

A window is one "[renut A/B]" line with 10 s in one half. Its shadow draws come from the GPU profile block that ends
about 3 s before it (7 of its 10 s), used only when the window before it is in the same half, so that the block lies
wholly in one half. The fit: frame ms = a + b x (draws - shadow draws) + c x on, least squares (no numpy here).
"""
import re
import statistics as st
import sys

log = sys.argv[1]
target = '995'
if '--target' in sys.argv:
    target = sys.argv[sys.argv.index('--target') + 1]
# 2026-12-14 (run CA): how far before a window its GPU block may end (the block's 10 s must lie in the window's half,
# which the same-half rule below makes so up to 10 s; the logs' two 10 s clocks drift apart between runs).
lag = float(sys.argv[sys.argv.index('--lag') + 1]) if '--lag' in sys.argv else 5.0

TS = re.compile(r'^\[\d{4}-\d\d-\d\d (\d\d):(\d\d):(\d\d)\.(\d+)\]')
HALF = re.compile(r'(on|off) ([0-9.]+) fps, render thread ([0-9.]+) ms a frame, GPU ([0-9.]+) ms a frame \(([0-9.]+) s\)'
                  r'(?:, CPU ([0-9.]+) ms a frame \(all threads\))?(?:, ([0-9.]+) draws a frame)?')
GPU_HEAD = re.compile(r'GPU profile: ([\d.]+) ms per frame over (\d+) frames')
GPU_LINE = re.compile(r'^\s+([\d.]+) ms  (.*?)(?:  \(([\d.]+) draws a frame\))?\s*$')


def secs(line):
    m = TS.match(line)
    if not m:
        return None
    h, mi, s, frac = m.groups()
    return int(h) * 3600 + int(mi) * 60 + int(s) + float('0.' + frac)


blocks = []  # (time, total draws a frame, shadow draws a frame, GPU ms)
windows = []  # (time, half, fps, render ms, GPU ms, draws a frame, CPU ms)
cur = None
for line in open(log, encoding='utf-8', errors='replace'):
    m = GPU_HEAD.search(line)
    if m:
        cur = {'t': secs(line), 'gpu': float(m.group(1)), 'kinds': {}}
        blocks.append(cur)
        continue
    if cur is not None:
        m = GPU_LINE.match(line)
        if m:
            cur['kinds'][m.group(2)] = float(m.group(3) or 0)
            continue
        cur = None
    if '[renut A/B]' in line and ('(target %s)' % target) in line:
        t = secs(line)
        halves = [h for h in HALF.finditer(line) if float(h.group(5)) >= 9.5 and h.group(7)]
        if len(halves) == 1:
            half, fps, r, g, _s, cpu, d = halves[0].groups()
            windows.append((t, half, float(fps), float(r), float(g), float(d), float(cpu or 0)))
        else:
            windows.append((t, 'mixed', 0, 0, 0, 0, 0))

rows = []
for i, w in enumerate(windows):
    if w[1] == 'mixed' or i == 0 or windows[i - 1][1] != w[1]:
        continue
    near = [b for b in blocks if b['t'] is not None and w[0] - lag <= b['t'] <= w[0] - 1.0]
    if not near:
        continue
    b = near[-1]
    shadow = b['kinds'].get('draws 800x800 depth', 0.0)
    total = sum(b['kinds'].values())
    # The window's own draws (the A/B line's) less the block's shadow draws scaled to them.
    scene = w[5] - shadow * (w[5] / total) if total > 0 else w[5]
    rows.append({'t': w[0], 'half': w[1], 'fps': w[2], 'render': w[3], 'gpu': w[4], 'draws': w[5], 'cpu': w[6],
                 'shadow': shadow * (w[5] / total) if total > 0 else 0.0, 'scene': scene})

if '-v' in sys.argv:
    for x in rows:
        print('%8.1f %-3s %5.1f fps  render %5.2f  GPU %5.2f  draws %5.0f  shadow %4.0f  scene %4.0f  CPU %5.1f' % (
            x['t'], x['half'], x['fps'], x['render'], x['gpu'], x['draws'], x['shadow'], x['scene'], x['cpu']))


def lstsq(F, Y):
    k = len(F[0])
    A = [[sum(f[i] * f[j] for f in F) for j in range(k)] + [sum(f[i] * y for f, y in zip(F, Y))] for i in range(k)]
    inv = [[1.0 if i == j else 0.0 for j in range(k)] for i in range(k)]
    for c in range(k):
        p = max(range(c, k), key=lambda r: abs(A[r][c]))
        A[c], A[p] = A[p], A[c]
        inv[c], inv[p] = inv[p], inv[c]
        piv = A[c][c]
        A[c] = [a / piv for a in A[c]]
        inv[c] = [a / piv for a in inv[c]]
        for r in range(k):
            if r != c:
                f = A[r][c]
                A[r] = [a - f * b for a, b in zip(A[r], A[c])]
                inv[r] = [a - f * b for a, b in zip(inv[r], inv[c])]
    return [A[i][k] for i in range(k)], inv


def fit(sel, label, what='frame'):
    if len(sel) < 5 or len({x['half'] for x in sel}) < 2:
        print('%s: too few windows (%d)' % (label, len(sel)))
        return
    F = [[1.0, x['scene'], 1.0 if x['half'] == 'on' else 0.0] for x in sel]
    Y = [1000.0 / x['fps'] if what == 'frame' else x['shadow'] for x in sel]
    c, inv = lstsq(F, Y)
    res = [y - sum(a * b for a, b in zip(f, c)) for f, y in zip(F, Y)]
    s2 = sum(v * v for v in res) / (len(Y) - len(c))
    se = (s2 * inv[-1][-1]) ** 0.5
    if what == 'frame':
        print('%s: on - off = %+.2f ms a frame (se %.2f), %d windows; slope %.2f us a scene draw; at 600 scene '
              'draws %.2f / %.2f fps (off / on)' % (label, c[2], se, len(Y), c[1] * 1000, 1000 / (c[0] + 600 * c[1]),
                                                    1000 / (c[0] + 600 * c[1] + c[2])))
    else:
        base = c[0] + 600 * c[1]
        print('%s: on - off = %+.0f shadow draws a frame (se %.0f), %d windows; at 600 scene draws %.0f off, %.0f on '
              '(%+.0f %%)' % (label, c[2], se, len(Y), base, base + c[2], 100 * c[2] / base if base else 0))


play = [x for x in rows if x['draws'] >= 300]
fit(play, 'play, at equal scene draws (outside the shadow map)')
fit(play, 'shadow-map draws, at equal scene draws', what='shadow')
for h in ('on', 'off'):
    s = [x for x in play if x['half'] == h]
    if s:
        print('%-3s n=%2d  fps %.2f  draws %4.0f  shadow %4.0f  scene %4.0f  render %.2f ms  GPU %.2f ms  CPU %.1f ms' % (
            h, len(s), 1000 / st.mean(1000 / x['fps'] for x in s), st.mean(x['draws'] for x in s),
            st.mean(x['shadow'] for x in s), st.mean(x['scene'] for x in s), st.mean(x['render'] for x in s),
            st.mean(x['gpu'] for x in s), st.mean([x['cpu'] for x in s if x['cpu'] > 0] or [0])))
