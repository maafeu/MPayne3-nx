#!/usr/bin/env python3
"""MPayne3-nx (2026-12-14): the animation track decoder's native loop in front of its generated function.

sub_82D484B8 (the animation track decoder) is generated code in one of app/generated/renut_recomp.*.cpp (app/generated
is the recompiled game and is not in the repository). This changes two lines of that file, each marked MP3-PATCH,
without adding or removing a line (so every other function of the file keeps its lines, and with them its PGO profile):

  1. the blank line after the file's first #include: the include of cpu/hot/mp3_anim_natives.h;
  2. the decoder's REX_FUNC_PROLOGUE() line: the native's call after it, which returns at once when the native did
     the call (mpayne3::anim::DecodeTrack; it declines with nothing written, and the generated statements then run).

Why it is exact, and what is declined: app/src/cpu/hot/mp3_anim_natives.h. The function's instructions (its PPC
comment lines) are checked against the ones the native was written from (a SHA-1 of them); if the decoder is not that
one, nothing is written and the script fails. Idempotent: a patched file is left as it is. tools/post_codegen.py runs
it after mp3_patch_reverb.py.

  python tools/mp3_patch_track.py [--gen <generated folder>] [--check]

--check: exit 1 when the decoder's file is not patched (writes nothing).
"""
import glob
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'
HEAD = 'DEFINE_REX_FUNC(sub_82D484B8) {\n'
PROLOGUE = '\tREX_FUNC_PROLOGUE();\n'
CALL = ('\tREX_FUNC_PROLOGUE(); if (::mpayne3::anim::DecodeTrack(ctx, base, &__imp__sub_82D484B8)) return;  ' + MARK +
        ' (tools/mp3_patch_track.py)\n')
INCLUDE = '#include "cpu/hot/mp3_anim_natives.h"  ' + MARK + ' (tools/mp3_patch_track.py)\n'
# SHA-1 of the decoder's PPC comment lines (each stripped, joined with newlines), as of the codegen of 2026-12-14.
INSTRUCTIONS_SHA1 = '41ce8d5f60787906d2912ff7d51590c596759753'  # --print-hash prints the current one


def fail(msg):
    sys.exit(f'mp3_patch_track: {msg}; nothing written (read app/src/cpu/hot/mp3_anim_natives.h and the new '
             f'generated decoder, then fix the anchors)')


def instructions(text, start):
    end = text.find('\n}\n', start)
    if end < 0:
        fail('the end of sub_82D484B8 is not found')
    lines = [l.strip() for l in text[start:end].split('\n')]
    return '\n'.join(l for l in lines if l.startswith('// ') and MARK not in l)


def main():
    args = sys.argv[1:]
    gen = os.path.join(ROOT, 'app', 'generated')
    if '--gen' in args:
        gen = args[args.index('--gen') + 1]
    check = '--check' in args
    files = [f for f in glob.glob(os.path.join(gen, 'renut_recomp.*.cpp'))
             if HEAD in open(f, encoding='utf-8', newline='').read()]
    if len(files) != 1:
        fail(f'sub_82D484B8 is defined in {len(files)} generated files, not one')
    path = files[0]
    text = open(path, encoding='utf-8', newline='').read()
    start = text.find(HEAD)
    if text.count(HEAD) != 1:
        fail('the decoder is not defined once')
    digest = hashlib.sha1(instructions(text, start).encode()).hexdigest()
    if '--print-hash' in args:
        print(digest)
        return
    if digest != INSTRUCTIONS_SHA1:
        fail(f'its instructions differ (SHA-1 {digest}, the native was written from {INSTRUCTIONS_SHA1})')
    after = start + len(HEAD)
    patched_call = text.startswith(CALL, after)
    first_nl = text.find('\n')
    patched_include = text.startswith(INCLUDE, first_nl + 1)
    if patched_call and patched_include:
        print(f'mp3_patch_track: {os.path.basename(path)} already patched')
        return
    if check:
        sys.exit(f'mp3_patch_track: {os.path.basename(path)} is not patched')
    if patched_call != patched_include:
        fail('the file is half patched')
    if not text.startswith('#include "renut_funcs.') or not text.startswith('\n', first_nl + 1):
        fail('the file does not start with its funcs include and a blank line')
    if not text.startswith(PROLOGUE, after):
        fail('the decoder does not start with REX_FUNC_PROLOGUE()')
    new = text[:after] + CALL + text[after + len(PROLOGUE):]
    new = new[:first_nl + 1] + INCLUDE + new[first_nl + 2:]
    if new.count('\n') != text.count('\n'):
        fail('the line count would change')
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(new)
    print(f'mp3_patch_track: {os.path.basename(path)} patched (the include, the native in front of sub_82D484B8)')


if __name__ == '__main__':
    main()
