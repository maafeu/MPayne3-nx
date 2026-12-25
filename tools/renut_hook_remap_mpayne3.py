#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): moves Renut's hook table (app/src/renut_engine/gpu/d3d/hooks/*.cpp) to Max Payne 3's
functions (XDK 2.0.21076). The base's lines are at Beautiful Katamari's addresses with N&B's address in their
`// katamari-nx: N&B sub_X` note (tools/renut_hook_remap_katamari.py); this works from N&B's address, so it is
idempotent and does not depend on Katamari's placement. docs/MPayne3-notes.md, "Renut's hooks at Max Payne 3's
addresses", has the evidence.

Sources, in this order:
  1. tools/renut_hook_map_mpayne3.txt: `<N&B sub> <this game's address or -> <evidence>` lines written by hand (they win;
     `-` = leave unhooked);
  2. the state tables by index: Set/GetRenderStateHook<N> and Set/GetSamplerStateHook<N> take record N of this game's
     render state table (0x831B26D8, 101 records) or sampler state table (0x831B2B98, 20 records), {getter, setter,
     default} at stride 12 (the same 101 / 20 records as N&B's; checked against xdk_sigmatch's leads: --verify).
Every other hook becomes BANJO_RENUT_UNHOOKED_* (compiled, registered nowhere). A target must be a function of the
generated tree, and two hooks may not take one address (the second is left unhooked and reported).

  python -P tools/renut_hook_remap_mpayne3.py [--dry-run] [--verify]
"""
import argparse
import glob
import os
import re
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOOKS = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu', 'd3d', 'hooks')
IMAGE = os.path.join(ROOT, 'out', 'renut_image.bin')
BASE = 0x82000000
RENDER, RENDER_N = 0x831B26D8, 101
SAMPLER, SAMPLER_N = 0x831B2B98, 20
LINE = re.compile(r'^(\s*)BANJO_RENUT_(UNHOOKED_)?(HOOK|HOOK_SHARED|HOOK_RAW|HOOK_RAW_SHARED)\((sub_[0-9A-F]{8})([,)])(.*)$')
NB = re.compile(r'N&B (sub_[0-9A-F]{8})')
STATE = re.compile(r'\b(Set|Get)(Render|Sampler)StateHook<(\d+)>')
NAME = re.compile(r'//\s*(D3D\w+)')
TAGS = ('  // katamari-nx:', '  // MPayne3-nx:')


def tables():
    img = open(IMAGE, 'rb').read()

    def rd(addr, n):
        w = struct.unpack_from('>%dI' % (3 * n), img, addr - BASE)
        return [(w[3 * i], w[3 * i + 1], w[3 * i + 2]) for i in range(n)]
    return {'Render': rd(RENDER, RENDER_N), 'Sampler': rd(SAMPLER, SAMPLER_N)}


def functions():
    names = set()
    rx = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC_IMPL)\((sub_[0-9A-F]{8})\)', re.M)
    for path in glob.glob(os.path.join(ROOT, 'app', 'generated', '*recomp*.cpp')):
        names.update(rx.findall(open(path, encoding='utf-8', errors='replace').read()))
    return names


def load_hand():
    hand = {}
    path = os.path.join(ROOT, 'tools', 'renut_hook_map_mpayne3.txt')
    if os.path.exists(path):
        for line in open(path, encoding='utf-8'):
            if not line.strip() or line.startswith('#'):
                continue
            nb, game, why = line.split(None, 2)
            hand[nb] = (None if game == '-' else f'sub_{game[-8:].upper()}', why.strip())
    return hand


def verify(tab):
    """xdk_sigmatch's state leads (2.0.6534 and 2.0.5632 tables) against the index mapping."""
    lines = {}
    for path in glob.glob(os.path.join(HOOKS, '*.cpp')):
        for line in open(path, encoding='utf-8'):
            m, s, n = LINE.match(line), STATE.search(line), NAME.search(line)
            if m and s and n:
                lines[n.group(1)] = s.groups()
    agree = disagree = 0
    for name in ('sigmatch_6534.txt', 'sigmatch_5632.txt'):
        for line in open(os.path.join(ROOT, 'out', name), encoding='utf-8'):
            p = line.split()
            if len(p) < 2 or p[1] == 'not' or p[0] not in lines:
                continue
            gs, kind, idx = lines[p[0]]
            rec = tab[kind][int(idx)]
            want = rec[0] if gs == 'Get' else rec[1]
            addr = int(p[1].rstrip(','), 16)
            if addr == want:
                agree += 1
            else:
                disagree += 1
                print(f'  {name}: {p[0]} lead {addr:08X}, table record {idx} {gs.lower()}ter {want:08X}')
    print(f'verify: {agree} leads agree with the index mapping, {disagree} disagree')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--verify', action='store_true')
    a = ap.parse_args()
    tab = tables()
    if a.verify:
        verify(tab)
        return
    funcs = functions()
    hand = load_hand()
    used, report = {}, []
    counts = {'hand': 0, 'state': 0, 'unhooked': 0}
    for name in sorted(os.listdir(HOOKS)):
        if not name.endswith('.cpp'):
            continue
        path = os.path.join(HOOKS, name)
        text = open(path, encoding='utf-8', newline='').read()
        nl = '\r\n' if '\r\n' in text else '\n'
        lines = text.split(nl)
        changed = False
        for k, line in enumerate(lines):
            m = LINE.match(line)
            if not m:
                continue
            indent, unhooked, kind, addr, sep, rest = m.groups()
            n = NB.search(rest)
            nb = n.group(1) if n else addr
            for tag in TAGS:
                if tag in rest:
                    rest = rest[:rest.index(tag)]
            target = why = None
            s = STATE.search(rest)
            if nb in hand:
                target, why = hand[nb]
                src = 'hand'
            elif s:
                gs, kind_s, idx = s.groups()
                rec = tab[kind_s][int(idx)]
                target = f'sub_{rec[0] if gs == "Get" else rec[1]:08X}'
                why = f'{kind_s.lower()} state {idx} {gs.lower()}ter (state table record {idx})'
                src = 'state'
            else:
                why = 'not placed yet'
            if target and target not in funcs:
                why = f'{target} is no function of the generated tree ({why})'
                target = None
            if target and target in used:
                why = f'{target} already taken by {used[target]}'
                target = None
            if target:
                used[target] = nb
                counts[src] += 1
                kind = {'HOOK_SHARED': 'HOOK', 'HOOK_RAW_SHARED': 'HOOK_RAW'}.get(kind, kind)
                new = f'{indent}BANJO_RENUT_{kind}({target}{sep}{rest}  // MPayne3-nx: N&B {nb}, {why}'
            else:
                counts['unhooked'] += 1
                new = f'{indent}BANJO_RENUT_UNHOOKED_{kind}({nb}{sep}{rest}  // MPayne3-nx: not hooked ({why})'
            report.append(f'{name:14s} {nb} -> {target or "-":12s} {why}')
            if new != line:
                lines[k] = new
                changed = True
        if changed and not a.dry_run:
            open(path, 'w', encoding='utf-8', newline='').write(nl.join(lines))
    os.makedirs(os.path.join(ROOT, 'out', 'renut_map'), exist_ok=True)
    out = os.path.join(ROOT, 'out', 'renut_map', 'remap_report.txt')
    open(out, 'w').write('\n'.join(report) + '\n')
    print(counts, 'report:', out)


if __name__ == '__main__':
    main()
