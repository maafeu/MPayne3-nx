#!/usr/bin/env python3
"""MPayne3-nx (2026-12-26): gyro aiming (app/src/mpayne3_gyro.cpp; key mpayne3_gyro, 0 by default).

sub_828068F8(look, zoom) turns the right stick into the frame's turn of the view (look +28 and +32), for the walking camera
(sub_82A7B590) and every aim camera (sub_8279CF08). Two calls go into it: at its start the game's own turn is put back
(Before), at its end, where the paths with and without the player's controls meet, the gyro's is added (After; r30 is the
look object, r31 the controls or 0).

Three lines of renut_recomp.*.cpp are changed in place, none added: the trained profile (pgo-inplace) of every other
function stays as it was. Idempotent. tools/post_codegen.py runs it.

  python tools/mp3_patch_gyro.py [--gen <generated folder>] [--check | --restore]
"""
import argparse
import glob
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEAD = 'DEFINE_REX_FUNC(sub_828068F8) {'
# no parameter names: a generated file after a machine copy's header has `ctx` as a macro (tools/mp3_patch_start_chapter.py)
DECL = 'namespace mpayne3::gyro { void Before(uint8_t*, uint32_t); void After(uint8_t*, uint32_t, uint32_t); } '
END = 'loc_82806984:'


def pairs(nl):
    """(the plain text, the patched text): the function's first two lines and the label before its epilogue"""
    return [(f'{nl}{HEAD}{nl}\tREX_FUNC_PROLOGUE();{nl}',
             f'{nl}{DECL}{HEAD}{nl}\tREX_FUNC_PROLOGUE(); ::mpayne3::gyro::Before(base, ctx.r3.u32);{nl}'),
            (f'{nl}{END}{nl}', f'{nl}{END} ::mpayne3::gyro::After(base, r30.u32, r31.u32);{nl}')]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', default=os.path.join(ROOT, 'app', 'generated'))
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--check', action='store_true', help='exit 1 when the function is not patched (writes nothing)')
    a = ap.parse_args()
    found = []
    for path in sorted(glob.glob(os.path.join(a.gen, 'renut_recomp.*.cpp'))):
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if HEAD in text:
            found.append((path, text))
    if len(found) != 1 or found[0][1].count(HEAD) != 1:
        sys.exit(f'mp3_patch_gyro: sub_828068F8 found in {len(found)} files: nothing written')
    path, text = found[0]
    edits = pairs('\r\n' if '\r\n' in text else '\n')
    is_plain = all(text.count(p) == 1 and text.count(m) == 0 for p, m in edits)
    is_mine = all(text.count(m) == 1 and text.count(p) == 0 for p, m in edits)
    if is_plain == is_mine:
        sys.exit(f'mp3_patch_gyro: not the form expected in {os.path.basename(path)}: nothing written')
    # the function between the two places: r30 and r31 are what the docstring says
    body = text[text.index(HEAD):text.index(END)]
    for line in ('\tr30.u64 = ctx.r3.u64;', '\tr31.u64 = ctx.r3.u64;', '\tsub_824E0760(ctx, base);',
                 '\tif (cr6.eq) goto loc_82806980;'):
        if body.count(line) != 1:
            sys.exit(f'mp3_patch_gyro: {line.strip()!r} is there {body.count(line)} times: nothing written')
    if a.check:
        print(f'mp3_patch_gyro: {"patched" if is_mine else "not patched"}')
        sys.exit(0 if is_mine else 1)
    if is_mine != a.restore:
        return print('mp3_patch_gyro: nothing to do')
    for p, m in edits:
        text = text.replace(m, p) if a.restore else text.replace(p, m)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(text)
    print(f'mp3_patch_gyro: {"restored" if a.restore else "patched"} in {os.path.basename(path)}')


if __name__ == '__main__':
    main()
