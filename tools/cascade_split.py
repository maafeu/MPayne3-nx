#!/usr/bin/env python3
# MPayne3-nx (2026-12-11): the shadow map's draws by cascade in a frame diagnostic (deadpool_frame_diag_at_s).
"""Each cascade is one pass into the 800x800 depth target (cleared, drawn, resolved into its own tile of the shadow
texture). For each frame_diag_*.log: the draws in each pass, and how many draws of the second pass repeat a draw of
the first (the same vertex shader, pixel shader and index count: the same caster drawn into both cascades, as near
as the log can tell), the number one cascade would not draw again.

  python tools/cascade_split.py FRAME_DIAG_LOG [...]
"""
import collections
import re
import sys

DRAW = re.compile(r'^DRAW #\d+: vs=([0-9A-F]+) ps=([0-9A-F]+) prim=(\d+) count=(\d+) .*?inst=(\d+)')
PASS = re.compile(r'^PASS .*depth=([0-9A-F]+) \((\d+)x(\d+) ')

for path in sys.argv[1:]:
    passes = []  # (WxH, [draw keys]) for every depth-only pass into a square target
    cur = None
    in_log = False
    for line in open(path, encoding='utf-8', errors='replace'):
        if line.startswith('=== 5.'):
            in_log = True
            continue
        if not in_log:
            continue
        if line.startswith('=== '):
            break
        m = PASS.match(line)
        if m:
            size = '%sx%s' % (m.group(2), m.group(3))
            cur = (size, []) if 'colors=0' in line else None
            if cur:
                passes.append(cur)
            continue
        if line.startswith(('RESOLVE', 'CLEAR')):
            continue
        m = DRAW.match(line)
        if m and cur is not None:
            cur[1].append(m.groups())
    shadow = [p for p in passes if p[0] == '800x800']
    print('%s: %d passes into the 800x800 depth target' % (path, len(shadow)))
    for i, (size, draws) in enumerate(shadow):
        print('  cascade %d: %d draws, %d indices' % (i + 1, len(draws), sum(int(d[3]) for d in draws)))
    if len(shadow) >= 2:
        a = collections.Counter(shadow[0][1])
        b = collections.Counter(shadow[1][1])
        both = sum((a & b).values())
        print('  draws of cascade 2 that repeat one of cascade 1 (vs, ps, prim, count, instances): %d of %d '
              '(%d of all %d)' % (both, len(shadow[1][1]), both, len(shadow[0][1]) + len(shadow[1][1])))
        # The same, in the same order (the longest common subsequence): the game walks its casters in one order,
        # so a caster drawn into both cascades keeps its place; equal meshes of different casters mostly do not.
        x, y = shadow[0][1], shadow[1][1]
        prev = [0] * (len(y) + 1)
        for i in range(len(x)):
            row = [0] * (len(y) + 1)
            for j in range(len(y)):
                row[j + 1] = prev[j] + 1 if x[i] == y[j] else max(prev[j + 1], row[j])
            prev = row
        print('  ... of them in the same order in both: %d' % prev[len(y)])
