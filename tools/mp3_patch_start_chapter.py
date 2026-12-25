#!/usr/bin/env python3
"""MPayne3-nx (2026-12-16): test runs only: the key mpayne3_start_chapter (app/src/mpayne3_game_switches.cpp) starts a new
game at chapter N the way the game itself changes level.

Every change of level (the menus, the scripts' natives, a chapter's end) ends in sub_821E9B10(level, ...). The call this
puts at its start turns the first change to a story level into one to the key's level, so the game's own level number is N
(mpayne3_start_level swaps two entries of the level list instead: the game still calls the level 1).

Two lines of renut_recomp.*.cpp are changed in place, none added: the trained profile (pgo-inplace) of every other
function stays as it was. Idempotent. tools/post_codegen.py runs it.

  python tools/mp3_patch_start_chapter.py [--gen <generated folder>] [--check | --restore]
"""
import argparse
import glob
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEAD = 'DEFINE_REX_FUNC(sub_821E9B10) {'
# 2026-12-18 (the sync with the ultimate base at 14672d47): the parameter has no name. tools/fixed_ctx.py (game-code idea 267)
# makes `ctx` a macro for the registers at x27 at the end of every generated header, which this line comes after; a
# parameter called ctx was that macro and the Switch build failed. OLD_DECL: the earlier form, still recognised.
DECL = 'namespace mpayne3::switches { void ChangeLevel(PPCContext&); } '
OLD_DECL = 'namespace mpayne3::switches { void ChangeLevel(PPCContext& ctx); } '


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
        sys.exit(f'mp3_patch_start_chapter: sub_821E9B10 found in {len(found)} files: nothing written')
    path, text = found[0]
    nl = '\r\n' if '\r\n' in text else '\n'
    plain = f'{nl}{HEAD}{nl}\tREX_FUNC_PROLOGUE();{nl}'
    mine = f'{nl}{DECL}{HEAD}{nl}\tREX_FUNC_PROLOGUE(); ::mpayne3::switches::ChangeLevel(ctx);{nl}'
    old_mine = f'{nl}{OLD_DECL}{HEAD}{nl}\tREX_FUNC_PROLOGUE(); ::mpayne3::switches::ChangeLevel(ctx);{nl}'
    if text.count(old_mine) == 1:  # patched by the earlier form: taken as the plain function first
        text = text.replace(old_mine, plain)
        if not a.restore and not a.check:
            print('mp3_patch_start_chapter: the earlier form taken out')
    is_plain, is_mine = text.count(plain) == 1, text.count(mine) == 1
    if is_plain == is_mine:
        sys.exit(f'mp3_patch_start_chapter: not the form expected in {os.path.basename(path)}: nothing written')
    if a.check:
        print(f'mp3_patch_start_chapter: {"patched" if is_mine else "not patched"}')
        sys.exit(0 if is_mine else 1)
    if is_mine != a.restore:
        return print('mp3_patch_start_chapter: nothing to do')
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(text.replace(mine, plain) if a.restore else text.replace(plain, mine))
    print(f'mp3_patch_start_chapter: {"restored" if a.restore else "patched"} in {os.path.basename(path)}')


if __name__ == '__main__':
    main()
