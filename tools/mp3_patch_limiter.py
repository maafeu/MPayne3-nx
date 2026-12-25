#!/usr/bin/env python3
"""MPayne3-nx (2026-12-04): the audio limiter's window maxima in its machine copy.

app/generated/hot/n_82C26BF8.h is tools/localize_native.py's bulk copy of sub_82C26BF8, the audio mixer's peak limiter
(app/generated is the recompiled game and is not in the repository). This adds four lines marked MP3-PATCH to the copy's
fast form f_sub_82C26BF8 (the original statements, o_sub_82C26BF8, stay as they are):

  1. after `#pragma once`: the include of cpu/hot/mp3_audio_natives.h;
  2. at the top of f_sub_82C26BF8: the flag and the maxima array;
  3. at the start of each enabled channel's sample loop (block 6): mpayne3::audio::LimiterWindowPrepare, which computes
     the 21-sample window maxima of the channel or declines;
  4. in the sample loop, right after the envelope's select (block 10): when prepared, f0 takes the sample's maximum and
     the loop goes on at loc_82C26EDC, past its window loops.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_audio_natives.h. Every anchor and the statements around it are
checked first (the output's address r22 + 4i, the history at r31 + 4*r29, the count r24); if the copy is not the one this
was written for, nothing is written and the script fails. Idempotent: a patched copy is left as it is.
tools/post_codegen.py runs it last.

  python tools/mp3_patch_limiter.py [--gen <generated folder>] [--check]

--check: exit 1 when the copy exists and is not patched (writes nothing).
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'

INCLUDE = '#include "cpu/hot/mp3_audio_natives.h"  ' + MARK + ' (tools/mp3_patch_limiter.py)\n'
DECLS = ('\tbool mp3_win = false;  ' + MARK + '\n'
         '\talignas(16) uint32_t mp3_max[::mpayne3::audio::kLimiterMaxN];  ' + MARK + '\n')
PREPARE = ('\tmp3_win = ::mpayne3::audio::LimiterWindowPrepare(base, r31.u32 + (r29.u32 << 2), r30.u32, r22.u32, '
           'r24.u32, mp3_max);  ' + MARK + '\n')
USE = ('\tif (mp3_win) { ll_f0.f64 = rex::ppc::SingleToDoubleAnyMode(mp3_max[ll_r5.u32]); goto loc_82C26EDC; }  ' + MARK +
       '\n')

F_HEAD = 'static void f_sub_82C26BF8(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'
SELECT = '\tll_f13.f64 = rex::ppc::GeZeroAnyMode(ll_f13.f64) ? f27.f64 : f26.f64;\n'

# Statements of the fast form that the patch relies on (each must be there, in this function).
REQUIRED = [
    '\tr22.s64 = l_r11.s64 + 29312;\n',            # the scratch output buffer
    '\tr23.u64 = ((uint32_t)(r24.u32 << 2));\n',    # 4 * count: the channel stride
    '\tr29.s64 = 48;\n',                            # the history index, 20 floats a channel
    '\tr26.u64 = r22.u64 - r30.u64;\n',             # output = r22 + (r4 - r30)
    '\tr30.u64 = r30.u64 + r23.u64;\n',
    '\tr26.u64 = r20.u64 + r26.u64;\n',
    '\tr29.s64 = r29.s64 + 20;\n',
    '\tll_r4.s64 = ll_r4.s64 + 4;\n',
    'loc_82C26EDC:\n',
]


def fail(msg):
    sys.exit(f'mp3_patch_limiter: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_audio_natives.h and the new copy, then fix the anchors)')


def patch(text):
    if text.count('#pragma once\n') != 1:
        fail('no single "#pragma once"')
    start = text.find(F_HEAD)
    if start < 0 or text.count(F_HEAD) != 1:
        fail('the fast form f_sub_82C26BF8 is not found once')
    end = text.find('\n}\n', start)
    if end < 0:
        fail('the end of f_sub_82C26BF8 is not found')
    body = text[start:end]
    for stmt in REQUIRED:
        if stmt not in body:
            fail(f'missing statement {stmt.strip()!r}')
    # 2: after the function's first line (REX_CARD_RUN_DECL).
    head_end = start + len(F_HEAD)
    # Since the sync with the ultimate base at 14672d47 (2026-12-18) the copy may first declare its vector temporaries
    # (`simde__m128i rex_uv0, rex_uv1;`): a declaration only, so the patch's lines still go right after REX_CARD_RUN_DECL.
    while text.startswith('\tsimde__m128i ', head_end) and '=' not in text[head_end:text.find('\n', head_end)]:
        head_end = text.find('\n', head_end) + 1
    if not text.startswith('\tREX_CARD_RUN_DECL\n', head_end):
        fail('f_sub_82C26BF8 does not start with REX_CARD_RUN_DECL')
    decl_at = head_end + len('\tREX_CARD_RUN_DECL\n')
    # 3: block 6, the sample loop's set-up (r3 = 20 samples of history, r4 = the input).
    hit6 = '\ts.Hit(6);\n\tl_r3.s64 = 20;\n\tl_r4.u64 = r30.u64;\n'
    i6 = body.find(hit6)
    if i6 < 0 or body.count(hit6) != 1:
        fail('block 6 (s.Hit(6), r3 = 20, r4 = r30) is not found once')
    prepare_at = start + i6 + len('\ts.Hit(6);\n')
    # 4: block 10, after the envelope's select, followed by the window loops' first branch.
    i10 = body.find('loc_82C26D20:\n')
    if i10 < 0:
        fail('loc_82C26D20 is not found')
    isel = body.find(SELECT, i10)
    nxt = '\tif (!cr6.lt) goto loc_82C26E14;\n'
    if isel < 0 or not body.startswith(nxt, isel + len(SELECT)):
        fail('the envelope select of block 10 is not followed by the window loops\' branch')
    # The window loops end at loc_82C26EDC: nothing between the select and that label may be a store or a call.
    loops = body[isel:body.find('loc_82C26EDC:\n')]
    for bad in ('STORE', '__imp__', 'f_sub_', 'ctx.'):
        if bad in loops.replace('ctx.fpscr.disableFlushMode()', ''):
            fail(f'the window loops contain {bad!r}')
    use_at = start + isel + len(SELECT)
    # Insert from the end so the offsets hold.
    out = text
    for at, line in sorted([(decl_at, DECLS), (prepare_at, PREPARE), (use_at, USE)], reverse=True):
        out = out[:at] + line + out[at:]
    p = out.find('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    path = os.path.join(gen, 'hot', 'n_82C26BF8.h')
    if not os.path.isfile(path):
        print('mp3_patch_limiter: no app/generated/hot/n_82C26BF8.h (sub_82C26BF8 has no bulk copy): nothing to patch; '
              'the limiter runs without the window maxima')
        return 0
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    if MARK in text:
        if text.count(MARK) != 5:
            fail(f'{text.count(MARK)} MP3-PATCH lines (5 expected)')
        print('mp3_patch_limiter: n_82C26BF8.h already patched')
        return 0
    if '--check' in sys.argv:
        print('mp3_patch_limiter: n_82C26BF8.h is NOT patched')
        return 1
    out = patch(text)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(out)
    print('mp3_patch_limiter: n_82C26BF8.h patched (the limiter\'s window maxima, 5 lines)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
