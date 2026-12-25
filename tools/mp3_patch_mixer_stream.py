#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the sound mixer's prefetches in its machine copies.

Puts mpayne3::stream::Mark, Note and NoteSpan (app/src/cpu/hot/mp3_stream_prefetch.h: what they do and why) before the
loads of the mixer's voice walk that miss the caches, in the fast forms of tools/localize_native.py's bulk copies
(app/generated/hot/n_*.h, not in the repository). Timing only: the lines read registers and write none.

Each place is named by the statement that follows it and by how many of that statement the function must hold; a copy that
does not have them as expected is an error, and nothing is written. Idempotent. tools/post_codegen.py runs it.

  python tools/mp3_patch_mixer_stream.py [--gen <generated folder>] [--check]
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-STREAM'
INCLUDE = '#include "cpu/hot/mp3_stream_prefetch.h"  ' + MARK + ' (tools/mp3_patch_mixer_stream.py)\n'


def load(to, at, off):
    return '\t%s.u64 = REX_LOAD_D_U32(%s.u32, %d);\n' % (to, at, off)


# function: [(the statement, how often it is there, which one (from 0), before it?, the call)]
PLACES = {
    '82FE9CC0': [
        (load('l_r10', 'l_r11', 4), 1, 0, True, 'Note(base, l_r11.u32)'),        # the first voice's node
        ('loc_82FE9D0C:\n', 1, 0, False, 'Note(base, r29.u32)'),                 # and the voice
        ('loc_82FE9D80:\n', 1, 0, False, 'Mark(base, r29.u32)'),
        (load('r28', 'r28', 4), 1, 0, True, 'Note(base, r28.u32)'),              # the next one's node
    ],
    '82FDC130': [(load('l_r11', 'l_r3', 188), 1, 0, True, 'NoteSpan(base, l_r3.u32, 272)')],
    '83005F90': [
        (load('l_r11', 'l_r3', 116), 1, 0, True, 'NoteSpan(base, l_r3.u32, 124)'),
        (load('l_r6', 'r29', 0), 1, 0, True, 'Note(base, r29.u32)'),
        (load('l_r9', 'l_r11', 0), 1, 0, True, 'Note(base, l_r11.u32)'),
        (load('l_r11', 'l_r7', 0), 1, 0, True, 'Note(base, l_r7.u32)'),
    ],
    '82FCD0E0': [
        (load('r31', 'l_r3', 0), 1, 0, True, 'Note(base, l_r10.u32)'),           # the gains
        (load('r28', 'l_r3', 32), 1, 0, True, 'Note(base, r31.u32)'),            # the voice's samples
    ],
    '82FD54E8': [
        (load('l_r11', 'l_r3', 104), 1, 0, True, 'Note(base, l_r3.u32 + 104u)'),
        (load('r29', 'l_r3', 608), 1, 0, True, 'Note(base, l_r3.u32 + 608u)'),
        (load('l_r3', 'r28', 184), 1, 0, False, 'Note(base, l_r3.u32)'),
    ],
    '82FD6278': [
        (load('r30', 'l_r3', 520), 1, 0, True, 'NoteSpan(base, l_r3.u32 + 488u, 92)'),
        (load('l_r11', 'r31', 568), 1, 0, False, 'Note(base, l_r11.u32)'),
        (load('l_r11', 'l_r11', 16), 1, 0, True, 'Note(base, l_r11.u32 + 16u)'),
    ],
    '82FD6388': [(load('l_r11', 'l_r3', 104), 1, 0, True, 'Note(base, l_r3.u32 + 104u)')],
    '83007E70': [
        (load('l_r11', 'l_r3', 80), 1, 0, True, 'NoteSpan(base, l_r3.u32, 272)'),
        (load('r29', 'l_r11', 0), 1, 0, True, 'Note(base, l_r11.u32)'),
        (load('l_r11', 'r29', 44), 1, 0, True, 'Note(base, r29.u32 + 44u)'),
        ('\tl_r11.u64 = REX_LOAD_D_U16(l_r11.u32, 12);\n', 2, 0, True, 'Note(base, l_r11.u32 + 12u)'),
    ],
}


def fail(name, msg):
    sys.exit(f'mp3_patch_mixer_stream: {name}: {msg}: nothing written (see the new copy, then fix PLACES)')


def patch(name, text):
    head = f'static void f_sub_{name}(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {{\n'
    if text.count(head) != 1 or text.count('#pragma once\n') != 1:
        fail(name, 'the fast form is not found once')
    start = text.index(head)
    end = text.index('\n}\n', start)
    body = text[start:end]
    cuts = []
    for what, count, which, before, call in PLACES[name]:
        if body.count(what) != count:
            fail(name, f'{what.strip()!r} is there {body.count(what)} times, not {count}')
        at = -1
        for _ in range(which + 1):
            at = body.index(what, at + 1)
        cuts.append((at if before else at + len(what),
                     f'\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) ::mpayne3::stream::{call};  {MARK}\n'))
    for at, line in sorted(cuts, reverse=True):
        body = body[:at] + line + body[at:]
    out = text[:start] + body + text[end:]
    p = out.index('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    out, done = {}, 0
    for name in PLACES:
        path = os.path.join(gen, 'hot', f'n_{name}.h')
        if not os.path.isfile(path):
            print(f'mp3_patch_mixer_stream: no n_{name}.h (no bulk copy): left out')
            continue
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if MARK in text:
            done += 1
            continue
        out[path] = patch(name, text)
    if '--check' in sys.argv:
        print(f'mp3_patch_mixer_stream: {done} copies patched, {len(out)} not')
        return 1 if out else 0
    for path, text in out.items():
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(text)
    print(f'mp3_patch_mixer_stream: {len(out)} copies patched, {done} already ({sum(map(len, PLACES.values()))} places)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
