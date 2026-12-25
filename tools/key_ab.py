#!/usr/bin/env python3
# MPayne3-nx (2026-12-11, run MS_ab): an in-run A/B of a key that removes the draws of some render targets, compared at
# equal draws elsewhere (tools/shadow_far_ab.py's method, for any targets; first for mpayne3_mirror_skip, target 996).
"""The A/B's 10 s windows, each with its draws a frame by target from the GPU profile block that ends 0-7 s before
the window (renut_gpu_profile = 10: a block covers 10 s, so 3-10 s of it lie in the window), used only when the
window before it is in the same half, so that the block lies wholly in one half. "changed" are the targets the key
acts on; "rest" is every other draw (the scene's load, which the key does not change), scaled to the window's own
draws. The fit: frame ms = a + b x rest + c x on, least squares (no numpy here); c is what the key saves or costs at
equal load. Also each half's mean of the changed targets' draws.

  python tools/key_ab.py LOG --target 996 --changed "draws 336x189 color+depth" [--changed ...] [-v]
"""
import argparse
import re
import statistics as st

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


def lstsq(F, Y):
    n = len(F[0])
    A = [[sum(f[i] * f[j] for f in F) for j in range(n)] for i in range(n)]
    b = [sum(f[i] * y for f, y in zip(F, Y)) for i in range(n)]
    for i in range(n):
        p = A[i][i]
        for j in range(i + 1, n):
            k = A[j][i] / p
            for c in range(i, n):
                A[j][c] -= k * A[i][c]
            b[j] -= k * b[i]
    x = [0.0] * n
    for i in reversed(range(n)):
        x[i] = (b[i] - sum(A[i][c] * x[c] for c in range(i + 1, n))) / A[i][i]
    res = [y - sum(xi * fi for xi, fi in zip(x, f)) for f, y in zip(F, Y)]
    dof = max(1, len(Y) - n)
    s2 = sum(r * r for r in res) / dof
    # The standard errors: the diagonal of s2 (F'F)^-1, by solving for each unit vector.
    M = [[sum(f[i] * f[j] for f in F) for j in range(n)] for i in range(n)]
    se = []
    for k in range(n):
        A2 = [row[:] + [1.0 if r == k else 0.0] for r, row in enumerate(M)]
        for i in range(n):
            p = A2[i][i]
            for j in range(i + 1, n):
                q = A2[j][i] / p
                for c in range(i, n + 1):
                    A2[j][c] -= q * A2[i][c]
        y = [0.0] * n
        for i in reversed(range(n)):
            y[i] = (A2[i][n] - sum(A2[i][c] * y[c] for c in range(i + 1, n))) / A2[i][i]
        se.append((s2 * y[k]) ** 0.5)
    return x, se, s2 ** 0.5


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('log')
    ap.add_argument('--target', required=True)
    ap.add_argument('--changed', action='append', required=True)
    ap.add_argument('--min-draws', type=float, default=300.0, help='windows with fewer draws a frame are left out')
    ap.add_argument('-v', action='store_true')
    a = ap.parse_args()
    blocks, windows, cur = [], [], None
    for line in open(a.log, encoding='utf-8', errors='replace'):
        m = GPU_HEAD.search(line)
        if m:
            cur = {'t': secs(line), 'kinds': {}}
            blocks.append(cur)
            continue
        if cur is not None:
            m = GPU_LINE.match(line)
            if m:
                cur['kinds'][m.group(2)] = float(m.group(3) or 0)
                continue
            cur = None
        if '[renut A/B]' in line and ('(target %s)' % a.target) in line:
            halves = [h for h in HALF.finditer(line) if float(h.group(5)) >= 9.5 and h.group(7)]
            if len(halves) == 1:
                half, fps, r, g, _s, _cpu, d = halves[0].groups()
                windows.append((secs(line), half, float(fps), float(r), float(g), float(d)))
            else:
                windows.append((secs(line), 'mixed', 0, 0, 0, 0))
    rows = []
    for i, w in enumerate(windows):
        if w[1] == 'mixed' or i == 0 or windows[i - 1][1] != w[1] or w[5] < a.min_draws:
            continue
        near = [b for b in blocks if b["t"] is not None and w[0] - 7.0 <= b["t"] <= w[0]]
        if not near:
            continue
        k = near[-1]['kinds']
        total = sum(v for n, v in k.items() if n.startswith('draws '))
        if total <= 0:
            continue
        scale = w[5] / total
        changed = sum(k.get(n, 0.0) for n in a.changed) * scale
        rows.append({'t': w[0], 'half': w[1], 'fps': w[2], 'ms': 1000.0 / w[2], 'render': w[3], 'gpu': w[4],
                     'draws': w[5], 'changed': changed, 'rest': w[5] - changed})
    if a.v:
        for x in rows:
            print('%8.0f %-3s %5.2f fps  render %5.2f  GPU %5.2f  draws %5.0f  changed %4.0f  rest %5.0f' % (
                x['t'], x['half'], x['fps'], x['render'], x['gpu'], x['draws'], x['changed'], x['rest']))
    for half in ('on', 'off'):
        sel = [x for x in rows if x['half'] == half]
        if sel:
            print('%-3s %2d windows: %5.2f fps (mean of frame ms %5.2f), draws %5.0f, changed %4.0f, rest %5.0f, '
                  'render %5.2f ms, GPU %5.2f ms' % (
                      half, len(sel), 1000.0 / st.mean(x['ms'] for x in sel), st.mean(x['ms'] for x in sel),
                      st.mean(x['draws'] for x in sel), st.mean(x['changed'] for x in sel),
                      st.mean(x['rest'] for x in sel), st.mean(x['render'] for x in sel),
                      st.mean(x['gpu'] for x in sel)))
    if len(rows) >= 5 and {x['half'] for x in rows} == {'on', 'off'}:
        F = [[1.0, x['rest'], 1.0 if x['half'] == 'on' else 0.0] for x in rows]
        for what in ('ms', 'render', 'gpu'):
            c, se, sd = lstsq(F, [x[what] for x in rows])
            print('fit %-6s: %6.2f + %.2f us x rest draw; on - off %+.2f ms (standard error %.2f); residual %.2f ms'
                  % (what, c[0], 1000 * c[1], c[2], se[2], sd))


if __name__ == '__main__':
    main()
