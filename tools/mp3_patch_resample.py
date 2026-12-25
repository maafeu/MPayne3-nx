#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the audio mixer's resampler in its machine copies.

sub_82FF0F10 has a bulk copy of its own (app/generated/hot/n_82FF0F10.h) and a second one inside its caller's
(n_82FF1360.h); app/generated is the recompiled game and is not in the repository. This adds lines marked MP3-PATCH to
the fast form f_sub_82FF0F10 of both (the original statements, o_sub_82FF0F10, stay as they are):

  1. after `#pragma once`: the include of cpu/hot/mp3_audio_natives.h;
  2. in front of the test that enters the loop of sixteen outputs: mpayne3::audio::Resample, which makes every full
     group of four outputs or declines; when it ran, r4 moves past them, the output's pages are marked and the copy
     goes on at loc_82FF12CC (the last one to three outputs);
  3. in front of loc_82FF12CC: the verify mode's comparison.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_audio_natives.h. The function's generated statements are
checked by their SHA-1 first: if a copy is not the one this was written for, nothing is written and the script fails.
Idempotent: a patched copy is left as it is. tools/post_codegen.py runs it after the copies are written.

  python tools/mp3_patch_resample.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when a copy exists and is not patched (writes nothing).
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'
NAMES = ('n_82FF0F10.h', 'n_82FF1360.h')
# 2026-12-18, since the sync with the ultimate base at 14672d47 (was 786fce778c53758190e4e6b98cdba64a877707bf; the same
# in both copies). The differences, and why the patch is still exact:
#   - `simde__m128i rex_uv0, rex_uv1;` in front of REX_CARD_RUN_DECL, and in the set-up two splats of the stack words at
#     r1 + 84 and r1 + 92 as tools/vec_unaligned_loads.py's REX_LOAD_SPLAT (v27 and v12: the same words). Both are loaded
#     and read before the call's place (in front of `if (cr6.eq) goto loc_82FF11E4;`), so the jump skips neither.
#   - the loops' merged 16-byte stores mark REX_CARD(ea) alone, no longer REX_CARD(ea + 16u) (localize_native.py's
#     MERGED_ONE_CARD): the native still marks every page of [r4, r4 + 16 * groups), all the loops' pages.
#   - the call to the inlined f_sub_82FB0BD0 after loc_82FF1338 takes the run (rex_card_run) and keeps no run of its
#     own: the cards our marks leave pending go on through it to the return's REX_CARD_FLUSH, as the loops' own did.
#   No write-back was moved onto the paths the jump leaves out (the return's list and the gotos to loc_82FF11E4,
#   loc_82FF12CC are as before); the call reads r5 (count), r11 (step), r3, r31, v0, r4, all still locals of those names.
BODY_SHA1 = '70128d5bb5092f27e2c9df72fc5b66aa5b509d3c'

INCLUDE = '#include "cpu/hot/mp3_audio_natives.h"  ' + MARK + ' (tools/mp3_patch_resample.py)\n'
DECL = '\tbool mp3_rs_check = false;  // MP3-PATCH\n\tuint32_t mp3_rs_at = 0;  // MP3-PATCH\n'
CALL = '''\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {  // MP3-PATCH
\t\tctx.fpscr.enableFlushMode();  // MP3-PATCH (as in the loops)
\t\tconst uint32_t mp3_n = l_r5.u32 >> 2;  // MP3-PATCH
\t\tif (::mpayne3::audio::Resample(base, l_r4.u32, mp3_n, &l_r3.u64, l_r11.u64, &r31.u64, &l_v0, &mp3_rs_check)) {  // MP3-PATCH
\t\t\tconst uint64_t mp3_at = l_r4.u32, mp3_end = mp3_at + 16u * mp3_n;  // MP3-PATCH
\t\t\tfor (uint64_t mp3_p = mp3_at & ~uint64_t(0xFFF); mp3_p < mp3_end; mp3_p += 0x1000u) REX_CARD(uint32_t(mp3_p));  // MP3-PATCH
\t\t\tl_r4.s64 = l_r4.s64 + int64_t(16u * mp3_n);  // MP3-PATCH
\t\t\tgoto loc_82FF12CC;  // MP3-PATCH
\t\t}  // MP3-PATCH
\t\tmp3_rs_at = l_r4.u32;  // MP3-PATCH
\t}  // MP3-PATCH
'''
CHECK = ('\tif (mp3_rs_check) [[unlikely]] { const PPCVRegister a = l_v0; '
         '::mpayne3::audio::ResampleVerifyEnd(REX_RAW_ADDR(mp3_rs_at), l_r3.u64, r31.u64, &a); }  // MP3-PATCH\n')

HEAD = 'static void f_sub_82FF0F10(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'
HEAD_INLINE = HEAD.replace('static void', 'static inline void')
DECL_AT = '\tREX_CARD_RUN_DECL\n'
CALL_AT = '\tif (cr6.eq) goto loc_82FF11E4;\n'
CHECK_AT = 'loc_82FF12CC:\n'


def fail(name, msg):
    sys.exit(f'mp3_patch_resample: {name}: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_audio_natives.h and the new copy, then fix the anchors)')


def body_of(name, text):
    heads = [h for h in (HEAD, HEAD_INLINE) if text.count(h) == 1]
    if len(heads) != 1:
        fail(name, 'the fast form f_sub_82FF0F10 is not found once')
    start = text.index(heads[0]) + len(heads[0])
    end = text.find('\n}\n', start)
    if end < 0:
        fail(name, 'the end of f_sub_82FF0F10 is not found')
    return start, text[start:end]


def body_sha(body):
    """The function's statements, without the guard's calls; the two words it stores on its stack and loads back may be
    forwarded (a copy of its own) or read again (inside the caller's copy): the same value."""
    keep = []
    for line in body.splitlines():
        line = line.strip()
        if not line or line.startswith('//') or line.startswith('s.Hit('):
            continue
        line = line.replace('l_r11.u64 = REX_LOAD_D_U64(l_r1.u32, 80);', 'l_r11.u64 = l_f10.u64;  /*fwd*/')
        line = line.replace('l_r3.u64 = REX_LOAD_D_U64(l_r1.u32, 88);', 'l_r3.u64 = l_f9.u64;  /*fwd*/')
        keep.append(re.sub(r'\s+', ' ', line))
    return hashlib.sha1('\n'.join(keep).encode()).hexdigest()


def patch(name, text):
    if text.count('#pragma once\n') != 1:
        fail(name, 'no single "#pragma once"')
    start, body = body_of(name, text)
    sha = body_sha(body)
    if sha != BODY_SHA1:
        fail(name, f'the function\'s statements have SHA-1 {sha}, not {BODY_SHA1}')
    # 2026-12-18, since the sync with the ultimate base at 14672d47: tools/vec_unaligned_loads.py's temporaries are
    # declared (no initialiser) on the first line, in front of REX_CARD_RUN_DECL; our declarations still go right after
    # REX_CARD_RUN_DECL, in front of every goto.
    uv = re.match(r'\tsimde__m128i rex_uv\d+(?:, rex_uv\d+)*;\n', body)
    lead = uv.end() if uv else 0
    if not body.startswith(DECL_AT, lead) or body.count(CALL_AT) != 1 or body.count(CHECK_AT) != 1:
        fail(name, 'an anchor is not found once')
    out = text
    for at, line in sorted([(start + lead + len(DECL_AT), DECL), (start + body.index(CALL_AT), CALL),
                            (start + body.index(CHECK_AT), CHECK)], reverse=True):
        out = out[:at] + line + out[at:]
    p = out.find('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    todo, missing = [], 0
    for name in NAMES:
        path = os.path.join(gen, 'hot', name)
        if not os.path.isfile(path):
            print(f'mp3_patch_resample: no app/generated/hot/{name}: nothing to patch there')
            continue
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if MARK in text:
            print(f'mp3_patch_resample: {name} already patched')
        elif '--print-sha' in sys.argv:
            print(name, body_sha(body_of(name, text)[1]))
        elif '--check' in sys.argv:
            print(f'mp3_patch_resample: {name} is NOT patched')
            missing = 1
        else:
            todo.append((name, path, patch(name, text)))
    for name, path, out in todo:
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(out)
        print(f'mp3_patch_resample: {name} patched (the resampler\'s loops, {out.count(MARK)} lines)')
    return missing


if __name__ == '__main__':
    sys.exit(main())
