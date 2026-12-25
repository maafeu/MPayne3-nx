#!/usr/bin/env python3
# MPayne3-nx (2026-12-11): a frame diagnostic's draws by pass, and in each pass by shader pair (deadpool_frame_diag_at_s).
"""For each frame_diag_*.log: every pass with draws (its colour targets, size, format and depth target), its draws
grouped by vertex/pixel shader pair with the index counts, blending and colour-write mask, and which shader pairs
also appear in other passes (the same geometry drawn again into another target).

  python tools/scene_draws.py FRAME_DIAG_LOG [--min 5] [--top 8] [--names]

--names gives each shader pair the game's effect file (its pixel shader's, or with no pixel shader its vertex
shader's): out/renut_shader_dump's shaders matched by SHA-256 to out/mpayne3_shader_files.json's containers
(tools/mpayne3_shader_files.py), "default.xex" for a shader of the image.
"""
import argparse
import collections
import hashlib
import json
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))


def effect_names(root=os.path.join(HERE, '..', 'out')):
    """{('vs'|'ps', first 8 hex digits upper-case): effect file} from the shader dump and the shader files map."""
    m = json.load(open(os.path.join(root, 'mpayne3_shader_files.json'), encoding='utf-8'))
    by_sha = {c['sha256']: f['entry'].split('/')[-1] for f in m['files'] for c in f['containers']}
    image = set(m['image_sha256'])
    names = {}
    dump = os.path.join(root, 'renut_shader_dump')
    for n in os.listdir(dump):
        k = re.fullmatch(r'(vs|ps)_([0-9a-f]{16})\.bin', n)
        if k:
            h = hashlib.sha256(open(os.path.join(dump, n), 'rb').read()).hexdigest()
            names[(k.group(1), k.group(2)[:8].upper())] = by_sha.get(h, 'default.xex' if h in image else '?')
    return names


def effect_of(names, pair):
    vs, ps = pair
    if ps != '00000000':
        return names.get(('ps', ps), '?')
    return names.get(('vs', vs), '?') + ' (no pixel shader)'

DRAW = re.compile(r'^DRAW #\d+: vs=([0-9A-F]+) ps=([0-9A-F]+) prim=(\d+) count=(\d+) .*?inst=(\d+) .*?'
                  r'blend=([0-9A-F]+) mask=([0-9A-F]+)')
PASS = re.compile(r'^PASS colors=(\d) c0=([0-9A-F]+) \((\d+x\d+) fmt (-?\d+) .*depth=([0-9A-F]+) \((\d+x\d+) ')


def passes_of(path):
    out, cur, in_log = [], None, False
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
            colors, _, size, fmt, _, dsize = m.groups()
            name = ('%s colour x%s fmt %s' % (size, colors, fmt)) if colors != '0' else 'depth only'
            cur = {'name': name + ('; depth %s' % dsize if dsize != '0x0' else ''), 'draws': []}
            out.append(cur)
            continue
        m = DRAW.match(line)
        if m and cur is not None:
            vs, ps, prim, count, inst, blend, mask = m.groups()
            cur['draws'].append({'pair': (vs[:8], ps[:8]), 'count': int(count), 'inst': int(inst),
                                 'blended': blend not in ('00010001',), 'mask': mask})
    return [p for p in out if p['draws']]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('logs', nargs='+')
    ap.add_argument('--min', type=int, default=5, help='passes with fewer draws are summed into one line')
    ap.add_argument('--top', type=int, default=8, help='shader pairs shown per pass')
    ap.add_argument('--names', action='store_true', help='each pass by the game\'s effect files')
    a = ap.parse_args()
    names = effect_names() if a.names else None
    for path in a.logs:
        ps = passes_of(path)
        total = sum(len(p['draws']) for p in ps)
        print('%s: %d draws in %d passes' % (path, total, len(ps)))
        where = collections.defaultdict(set)
        for i, p in enumerate(ps):
            for d in p['draws']:
                where[d['pair']].add(i)
        small = 0
        for i, p in enumerate(ps):
            d = p['draws']
            if len(d) < a.min:
                small += len(d)
                continue
            print('  pass %d: %d draws  %s  (%d indices)' % (i, len(d), p['name'], sum(x['count'] for x in d)))
            if names is not None:
                fx = collections.Counter(effect_of(names, x['pair']) for x in d)
                print('      ' + ', '.join('%s %d' % (k, n) for k, n in fx.most_common()))
                continue
            c = collections.Counter(x['pair'] for x in d)
            for pair, n in c.most_common(a.top):
                xs = [x for x in d if x['pair'] == pair]
                idx = sorted(x['count'] for x in xs)
                other = sorted(j for j in where[pair] if j != i)
                print('      %4d  vs %s ps %s  indices median %6d  %s%s%s' % (
                    n, pair[0], pair[1], idx[len(idx) // 2],
                    'blended ' if any(x['blended'] for x in xs) else '',
                    'no colour writes ' if all(x['mask'] == '0' for x in xs) else '',
                    ('also in passes %s' % other) if other else ''))
            rest = len(d) - sum(n for _, n in c.most_common(a.top))
            if rest:
                print('      %4d  in %d other shader pairs' % (rest, len(c) - min(len(c), a.top)))
        print('  %d draws in passes of fewer than %d draws' % (small, a.min))


if __name__ == '__main__':
    main()
