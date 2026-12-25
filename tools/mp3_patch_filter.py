#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the mixer's filter cascade in its machine copy.

app/generated/hot/n_82C25C30.h is tools/localize_native.py's bulk copy of sub_82C25C30 (app/generated is the recompiled
game and is not in the repository). This adds lines marked MP3-FILTER to its fast form f_sub_82C25C30 (the original
statements, o_sub_82C25C30, stay as they are):

  1. before the channel loop: mpayne3::filter::Cascade, which runs every channel or declines; when it ran, the copy goes
     to the end (loc_82C25F7C);
  2. at that end: the verify mode's comparison.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_filter_natives.h. The function's generated statements are
checked by their SHA-1 first: if the copy is not the one this was written for, nothing is written and the script fails.
Idempotent: a patched copy is left as it is. tools/post_codegen.py runs it.

  python tools/mp3_patch_filter.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when the copy exists and is not patched (writes nothing).
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-FILTER'
NAME = 'n_82C25C30.h'
# 2026-12-18, since the sync with the ultimate base at 14672d47: was fbbb9799bea9dd53e2a609148b27d4c9e99f63c1. Every
# difference, and why the call is still exact:
#   - the return's write-back (ctx.f1 .. f4, ctx.r4) moved onto the paths that reach loc_82C25F7C: the loop's
#     fall-through (WRITE_BACK, just before the label) and, as "ctx.r4 = l_r4" alone, CALL_AT's jump (l_f1 .. l_f4 are
#     not written before it); the first jump, on the filter being off, has none (nothing written yet). The call's
#     goto would skip WRITE_BACK, so it now makes the same write-back first (CALL): the registers at loc_82C25F7C are
#     what the return wrote before (l_f1 .. l_f4 still their entry values, l_r4 = 1), as in the copy before the sync;
#   - two repeated card marks removed in the loops, "REX_CARD(l_r11 + 12)" after "REX_CARD(l_r11 + 0)" of the same
#     samples: statements the call replaces; Cascade marks every page of the channels and of the states itself;
#   - CALL_AT became "if (cr6.eq) { ctx.r4 = l_r4; goto loc_82C25F7C; }" (the anchor follows; the call still comes
#     after it, with flush mode off and the channel count above 0). The first line is still REX_CARD_RUN_DECL; l_r3,
#     l_r5, l_r6 and l_r7 are still locals, read unchanged up to the call; the function calls no copy.
BODY_SHA1 = 'bd96b035db4064ffc54e44830d51027bc22e3baf'

INCLUDE = '#include "cpu/hot/mp3_filter_natives.h"  ' + MARK + ' (tools/mp3_patch_filter.py)\n'
DECL = '\tbool mp3_fc_check = false;  // MP3-FILTER\n'
WRITE_BACK = 'ctx.f1 = l_f1; ctx.f2 = l_f2; ctx.f3 = l_f3; ctx.f4 = l_f4; ctx.r4 = l_r4;'
CALL = '''\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {  // MP3-FILTER
\t\tif (::mpayne3::filter::Cascade(base, l_r3.u32, l_r5.u32, l_r6.u32, l_r7.u32, &mp3_fc_check, [&](uint32_t p) { REX_CARD(p); })) { ''' + WRITE_BACK + ''' goto loc_82C25F7C; }  // MP3-FILTER
\t}  // MP3-FILTER
'''
CHECK = '\tif (mp3_fc_check) [[unlikely]] { mp3_fc_check = false; ::mpayne3::filter::CascadeVerifyEnd(); }  // MP3-FILTER\n'

HEAD = 'static void f_sub_82C25C30(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'
DECL_AT = '\tREX_CARD_RUN_DECL\n'
CALL_AT = '\tif (cr6.eq) { ctx.r4 = l_r4; goto loc_82C25F7C; }\n'  # 2026-12-18 (sync, 14672d47): its write-back
CHECK_AT = 'loc_82C25F7C:\n'


def fail(msg):
    sys.exit(f'mp3_patch_filter: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_filter_natives.h and the new copy, then fix the anchors)')


def body_of(text):
    if text.count(HEAD) != 1:
        fail('the fast form f_sub_82C25C30 is not found once')
    start = text.index(HEAD) + len(HEAD)
    end = text.find('\n}\n', start)
    if end < 0:
        fail('the end of f_sub_82C25C30 is not found')
    return start, text[start:end]


def body_sha(body):
    keep = []
    for line in body.splitlines():
        line = line.strip()
        if not line or line.startswith('//') or line.startswith('s.Hit('):
            continue
        keep.append(re.sub(r'\s+', ' ', line))
    return hashlib.sha1('\n'.join(keep).encode()).hexdigest()


def patch(text):
    if text.count('#pragma once\n') != 1:
        fail('no single "#pragma once"')
    start, body = body_of(text)
    sha = body_sha(body)
    if sha != BODY_SHA1:
        fail(f'the function\'s statements have SHA-1 {sha}, not {BODY_SHA1}')
    if not body.startswith(DECL_AT) or body.count(CALL_AT) != 1 or body.count(CHECK_AT) != 1:
        fail('an anchor is not found once')
    # 2026-12-18, since the sync with the ultimate base at 14672d47: the write-back the call's goto skips is the line
    # just before loc_82C25F7C, and CALL repeats it (also checked by the SHA-1; said here so that the two stay one).
    if body.count('\t' + WRITE_BACK + '\n' + CHECK_AT) != 1:
        fail('the write-back before loc_82C25F7C is not the one the call repeats')
    out = text
    for at, line in sorted([(start + len(DECL_AT), DECL), (start + body.index(CALL_AT) + len(CALL_AT), CALL),
                            (start + body.index(CHECK_AT) + len(CHECK_AT), CHECK)], reverse=True):
        out = out[:at] + line + out[at:]
    p = out.find('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    path = os.path.join(gen, 'hot', NAME)
    if not os.path.isfile(path):
        print(f'mp3_patch_filter: no app/generated/hot/{NAME} (sub_82C25C30 has no bulk copy): nothing to patch')
        return 0
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    if MARK in text:
        print(f'mp3_patch_filter: {NAME} already patched')
        return 0
    if '--print-sha' in sys.argv:
        print(body_sha(body_of(text)[1]))
        return 0
    if '--check' in sys.argv:
        print(f'mp3_patch_filter: {NAME} is NOT patched')
        return 1
    out = patch(text)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(out)
    print(f'mp3_patch_filter: {NAME} patched (the filter cascade, {out.count(MARK)} lines)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
