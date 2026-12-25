#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the video decoder's transform and coefficient reader in the plane decoder's machine copy.

app/generated/hot/n_830C45E8.h (the bulk copy of the plane decoder sub_830C45E8) holds the fast forms of the functions
it calls, among them sub_830CB728 (a block's coefficients), sub_830CACC8, sub_830CB000 and sub_830CB3A8 (the 8x8
transform: put, put doubled, added to the other frame's block); app/generated is the recompiled game and is not in the
repository. This adds lines marked MP3-PATCH to the fast forms (the original statements, o_sub_*, stay as they are):

  1. after `#pragma once`: the include of cpu/hot/mp3_bink_natives.h;
  2. at the start of each of the four functions: the native call; when it ran, the pages written are marked and the
     function returns;
  3. in front of their only return: the verify mode's comparison;
  4. in the plane decoder, at the head of its loop over a line of blocks: a prefetch of the 64 bytes that follow, one
     line of pixels of both frames a block.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_bink_natives.h. The generated statements of all five
functions are checked by their SHA-1 first (the plane decoder's too: that it reads none of the registers the natives
leave alone was read from them): if the copy is not the one this was written for, nothing is written and the script
fails. Idempotent: a patched copy is left as it is. tools/post_codegen.py runs it after the copies are written.

  python tools/mp3_patch_bink.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when the copy exists and is not patched (writes nothing).
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'
NAME = 'n_830C45E8.h'
# 2026-12-18, since the sync with the ultimate base at 14672d47 (were e2f47bd9..., 22e39239..., 2366b224..., 5debfb6b...,
# 167ecf2d...). Every difference in the five, and why the patch is still exact:
#   - second card marks on one base gone (REX_CARD(r + 0); REX_CARD(r + 12) -> the first alone: Renut counts page P + 1
#     written when card P is zero; localize_native.py's idea 57): the patch's REX_CARD lines still mark every page
#     the natives write.
#   - the transforms sub_830CACC8, sub_830CB000 and sub_830CB3A8 (and the wrappers 830CB378, 830CB390 that call the first
#     two) have no run of their own: they take the plane decoder's (`u32& rex_card_run`), their REX_CARD_RUN_DECL is
#     gone and their return is a plain `return;` (the plane decoder marks what is pending at its next real call, fence
#     or return). The native call's marks go into that run in the same way, and its return is the same plain return
#     (below, block()).
#   - sub_830CB728 keeps its own run and REX_CARD_FLUSH; its byte stores through r29 and r24 are known stack stores
#     (stack_stores.py's REX_SD, no card), and its return writes back v63 alone (r3, r7, r8 and r12 no longer). The
#     native path writes back none, as before (app/src/cpu/hot/mp3_bink_natives.h: the plane decoder reads none of
#     them); the base's liveness now agrees for r3, r7, r8, r12, and the plane decoder hands over r1, r3, r4 alone.
#     v63 (zeroed and stored below the stack pointer) the native leaves as it was, as before the sync.
#   - the plane decoder: the run passed to its inlined callees (and no REX_CARD_FLUSH in front of 830C4270, 830CB390),
#     shorter hand-over lists at its real calls, `l_r1 = ctx.r1` no longer read back after __imp__sub_830CC5A8, and
#     f7, f8, r12 no longer written back at its return: only fewer reads of its registers, none added after the natives'
#     calls. Its loop head (loc_830C4A58, REX_LOOP_BARRIER_W) and r24, r29, r31 there are as before.
BODY_SHA1 = {
    '830C45E8': '03ed53207f25e8b8e73ff2bea570dcf2686e0913',
    '830CB728': '0ab12b9ed8271a1e4bb33b686cf3484624de9c6f',
    '830CACC8': 'cc1abb2e3ee352189e1636aeeb817743b826c54b',
    '830CB000': 'c5aadb5f90acfa737b930ff55d3a029a10b8744f',
    '830CB3A8': 'd0889fc682b8e23115986c7a085f2d755f2cd938',
}
# The functions whose run is the plane decoder's (their head takes `u32& rex_card_run`); 830CB728 keeps its own.
SHARED_RUN = ('830CACC8', '830CB000', '830CB3A8')
INCLUDE = '#include "cpu/hot/mp3_bink_natives.h"  ' + MARK + ' (tools/mp3_patch_bink.py)\n'
AT = '\tl_r12.u64 = ctx.lr;\n'
MEMORY = '{base, REX_RAW_ADDR(0xE0000000u)}'
LOOP = 'loc_830C4A58:\n'
LOOP_AT = '\tREX_LOOP_BARRIER_W();\n'


def mark(code):
    return ''.join(line + '  ' + MARK + '\n' for line in code.strip('\n').split('\n'))


def block(mode, quant, src, last):
    """The call in a transform; last: the last line's number.

    2026-12-18, since the sync with the ultimate base at 14672d47: the transforms' run is the plane decoder's, and their
    own return is a plain `return;` that leaves the run's pending page to the plane decoder. The native call's return
    is the same now (it had `REX_CARD_FLUSH();` in front, as the original's return had): its REX_CARD lines mark the
    same run as the original's stores would, and the plane decoder's next call, fence or return marks what is pending,
    as after the original. (A flush here would be exact too, only earlier.)"""
    call = mark(f'''
\tbool mp3_bk_check = false;
\tconst uint32_t mp3_bk_d = l_r3.u32, mp3_bk_s = l_r4.u32;
\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {{
\t\tif (::mpayne3::bink::Block({MEMORY}, ::mpayne3::bink::{mode}, mp3_bk_d, mp3_bk_s, l_r5.u32, {quant}, {src}, &mp3_bk_check)) {{
\t\t\tconst uint64_t mp3_bk_e = uint64_t(mp3_bk_d) + uint64_t({last}u) * mp3_bk_s + {last}u;
\t\t\tfor (uint64_t mp3_p = mp3_bk_d & ~0xFFFu; mp3_p <= mp3_bk_e; mp3_p += 0x1000u) REX_CARD(uint32_t(mp3_p));
\t\t\treturn;
\t\t}}
\t}}
''')
    check = mark(f'\tif (mp3_bk_check) [[unlikely]] ::mpayne3::bink::BlockCheck({MEMORY}, ::mpayne3::bink::{mode}, '
                 'mp3_bk_d, mp3_bk_s);')
    return call, check


COEFS = (mark(f'''
\tbool mp3_bk_check = false;
\tconst uint32_t mp3_bk_o = l_r3.u32, mp3_bk_r = l_r4.u32;
\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {{
\t\tif (::mpayne3::bink::Coefs({MEMORY}, mp3_bk_o, mp3_bk_r, &mp3_bk_check)) {{
\t\t\tREX_CARD(mp3_bk_o);
\t\t\tREX_CARD(mp3_bk_o + 127u);
\t\t\tREX_CARD(mp3_bk_r);
\t\t\tREX_CARD(mp3_bk_r + 11u);
\t\t\tREX_CARD_FLUSH();
\t\t\treturn;
\t\t}}
\t}}
'''), mark(f'\tif (mp3_bk_check) [[unlikely]] ::mpayne3::bink::CoefsCheck({MEMORY}, mp3_bk_o, mp3_bk_r);'))

AHEAD_ON = mark('\tconst bool mp3_bk_ahead = std::is_same_v<S, ::banjo::hot::Fast> && ::mpayne3::bink::AheadOn();')
AHEAD = mark('\tif (mp3_bk_ahead) ::mpayne3::bink::Ahead(REX_RAW_ADDR(r29.u32), REX_RAW_ADDR(r24.u32), r31.u32, r29.u32);')

PLAIN = {
    '830CB728': COEFS,
    '830CACC8': block('kPut', 'l_r6.u32', '0, 0', 7),
    '830CB000': block('kTwice', 'l_r6.u32', '0, 0', 15),
    # sub_830CB3A8 finds its quantiser from its number: lis -32226, addi -21632.
    '830CB3A8': block('kAdd', '(l_r6.u32 << 8) + 0x821DAB80u', 'l_r7.u32, l_r8.u32', 7),
}


def fail(msg):
    sys.exit(f'mp3_patch_bink: {NAME}: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_bink_natives.h and the new copy, then fix the anchors)')


def body_of(func, text):
    heads = list(re.finditer(r'^[^\n]*\bvoid f_sub_%s\([^\n]*\{\n' % func, text, re.M))
    if len(heads) != 1:
        fail(f'the fast form f_sub_{func} is not found once')
    start = heads[0].end()
    end = text.find('\n}\n', start)
    if end < 0:
        fail(f'the end of f_sub_{func} is not found')
    return start, text[start:end + 1]


def body_sha(body):
    """The function's statements, without the guard's calls (their numbers change with the list of copies)."""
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
    adds = []
    for func in BODY_SHA1:
        start, body = body_of(func, text)
        sha = body_sha(body)
        if sha != BODY_SHA1[func]:
            fail(f'the statements of f_sub_{func} have SHA-1 {sha}, not {BODY_SHA1[func]}')
        if body.count(AT) != 1:
            fail(f'f_sub_{func}: the link register\'s line is not found once')
        at = start + body.index(AT) + len(AT)
        if func == '830C45E8':
            loop = body.find(LOOP)
            barrier = body.find(LOOP_AT, loop)
            if loop < 0 or body.count(LOOP) != 1 or barrier < 0 or barrier - loop > 80:
                fail('the loop over the blocks is not found')
            adds += [(at, AHEAD_ON), (start + barrier + len(LOOP_AT), AHEAD)]
            continue
        # 2026-12-18, since the sync with the ultimate base at 14672d47: a transform's only return is a plain
        # `return;` (its run is the plane decoder's); 830CB728's is still `{ ...; REX_CARD_FLUSH(); return; }`. Which
        # function owns its run is checked too: the native call's return is written for it (block(), COEFS).
        head = text[text.rfind('\n', 0, start - 1) + 1:start]
        shared = 'u32& rex_card_run)' in head and 'REX_CARD_RUN_DECL' not in body
        own = 'u32& rex_card_run' not in head and body.startswith('\tREX_CARD_RUN_DECL\n')
        if not (shared if func in SHARED_RUN else own):
            fail(f'f_sub_{func}: its card run is not {"the caller" if func in SHARED_RUN else "its own"}\'s')
        form = r'^\treturn;\n' if func in SHARED_RUN else r'^\t\{[^\n]*REX_CARD_FLUSH\(\); return; \}\n'
        returns = [m.start() for m in re.finditer(form, body, re.M)]
        others = re.findall(r'^\t(?:return;|\{[^\n]*(?<!\(s\.Stopped\(\)\) )return; \})\n', body, re.M)
        if len(returns) != 1 or len(others) != 1:
            fail(f'f_sub_{func}: {len(returns)} returns, not one')
        call, check = PLAIN[func]
        adds += [(at, call), (start + returns[0], check)]
    out = text
    for at, line in sorted(adds, reverse=True):
        out = out[:at] + line + out[at:]
    p = out.find('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    path = os.path.join(gen, 'hot', NAME)
    if not os.path.isfile(path):
        print(f'mp3_patch_bink: no app/generated/hot/{NAME}: nothing to patch there')
        return 0
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    if MARK in text:
        print(f'mp3_patch_bink: {NAME} already patched')
        return 0
    if '--print-sha' in sys.argv:
        for func in BODY_SHA1:
            print(f"    '{func}': '{body_sha(body_of(func, text)[1])}',")
        return 0
    if '--check' in sys.argv:
        print(f'mp3_patch_bink: {NAME} is NOT patched')
        return 1
    out = patch(text)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(out)
    print(f'mp3_patch_bink: {NAME} patched (the video decoder, {out.count(MARK)} lines)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
