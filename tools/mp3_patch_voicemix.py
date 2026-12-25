#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the audio mixer's 5.1 voice mix in its machine copy.

app/generated/hot/n_82FCD0E0.h is tools/localize_native.py's bulk copy of sub_82FCD0E0 (app/generated is the recompiled
game and is not in the repository). This adds lines marked MP3-PATCH to the copy's fast form f_sub_82FCD0E0 (the
original statements, o_sub_82FCD0E0, stay as they are):

  1. after `#pragma once`: the include of cpu/hot/mp3_audio_natives.h;
  2. in front of the main loop's label loc_82FCD378: mpayne3::audio::VoiceMix, which runs every pass of the loop or
     declines; when it ran, r11, r4 and r9 move past the passes, the buffer's pages are marked and the copy goes on at
     loc_82FCD478, after the loop;
  3. after the loop (in front of loc_82FCD478): the verify mode's comparison.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_audio_natives.h. The loop's generated statements are checked
by their SHA-1 first (comments and the guard's s.Hit / s.Note / s.Stopped left out): if the copy is not the one this was
written for, nothing is written and the script fails. Idempotent: a patched copy is left as it is. tools/post_codegen.py
runs it after the copies are written.

  python tools/mp3_patch_voicemix.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when the copy exists and is not patched (writes nothing).
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'
NAME = 'n_82FCD0E0.h'
# 2026-12-18, since the sync with the ultimate base at 14672d47 (was 62dfe30492a3609edd1aee3b6f96970b78dc7508): the one
# change in the fingerprinted statements is tools/vec_unaligned_loads.py's at the loop's sample load: v60 = v41 | v42
# became `rex_uv7 = REX_LOAD_UNALIGNED(temp.u32);` and `v60 = rex_uv7` (the same 16 bytes at r4). rex_uv7 is loaded and
# read inside one pass of the loop, so the jump past the loop skips both; nothing after loc_82FCD478 reads it, and the
# native loads the same samples itself. No write-back moved onto the loop's exits (the return's list is unchanged).
LOOP_SHA1 = 'e5506a92d6cd4edca2e7344330d6831f23bffd2f'

INCLUDE = '#include "cpu/hot/mp3_audio_natives.h"  ' + MARK + ' (tools/mp3_patch_voicemix.py)\n'
CALL = '''\tbool mp3_mix_check = false;  // MP3-PATCH
\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {  // MP3-PATCH
\t\tif (::mpayne3::audio::VoiceMix(base, l_r11.u32, l_r4.u32, ctr.u32, r28.u32 != 0, &l_v0, &l_v13, &l_v12, &l_v61, &l_v62, &l_v63, &l_v3, &l_v4, &mp3_mix_check)) {  // MP3-PATCH
\t\t\tconst uint32_t mp3_at = l_r11.u32, mp3_end = mp3_at + 96u * ctr.u32;  // MP3-PATCH
\t\t\tfor (uint64_t mp3_p = mp3_at & ~0xFFFu; mp3_p < mp3_end; mp3_p += 0x1000u) REX_CARD(uint32_t(mp3_p));  // MP3-PATCH
\t\t\tl_r11.s64 = l_r11.s64 + int64_t(96u * ctr.u32);  // MP3-PATCH
\t\t\tl_r4.s64 = l_r4.s64 + int64_t(16u * ctr.u32);  // MP3-PATCH
\t\t\tl_r9.s64 = l_r11.s64 + 864;  // MP3-PATCH
\t\t\tctr.u64 = 0;  // MP3-PATCH
\t\t\tgoto loc_82FCD478;  // MP3-PATCH
\t\t}  // MP3-PATCH
\t}  // MP3-PATCH
\tconst uint32_t mp3_mix_at = l_r11.u32;  // MP3-PATCH
'''
CHECK = ('\tif (mp3_mix_check) [[unlikely]] { const PPCVRegister a = l_v0, b = l_v13, c = l_v12; '
         '::mpayne3::audio::VoiceMixVerifyEnd(REX_RAW_ADDR(mp3_mix_at), &a, &b, &c); }  // MP3-PATCH\n')

F_HEAD = 'static void f_sub_82FCD0E0(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'


def fail(msg):
    sys.exit(f'mp3_patch_voicemix: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_audio_natives.h and the new copy, then fix the anchors)')


def once(body, what):
    if body.count(what) != 1:
        fail(f'{what.strip()!r} is found {body.count(what)} times')
    return body.index(what)


def loop_sha(body):
    """The statements from the loop's set-up to its end and the tail, without the guard's calls."""
    a = once(body, 'loc_82FCD32C:\n')
    b = once(body, 'loc_82FCD47C:\n')
    keep = []
    for line in body[a:b].splitlines():
        line = line.strip()
        if not line or line.startswith('//') or line.startswith('s.Hit(') or line.startswith('if (s.Stopped())'):
            continue
        keep.append(re.sub(r'^if \(s\.Note\(.*?, 16\)\) ', '', line))
    return hashlib.sha1('\n'.join(keep).encode()).hexdigest()


def patch(text, want=True):
    if text.count('#pragma once\n') != 1:
        fail('no single "#pragma once"')
    start = text.find(F_HEAD)
    if start < 0 or text.count(F_HEAD) != 1:
        fail('the fast form f_sub_82FCD0E0 is not found once')
    end = text.find('\n}\n', start)
    if end < 0:
        fail('the end of f_sub_82FCD0E0 is not found')
    body = text[start:end]
    sha = loop_sha(body)
    if not want:
        return sha
    if sha != LOOP_SHA1:
        fail(f'the main loop\'s statements have SHA-1 {sha}, not {LOOP_SHA1}')
    at_call = start + once(body, 'loc_82FCD378:\n')
    at_check = start + once(body, 'loc_82FCD478:\n')
    # The set-up's goto past the loop (no passes) would cross the declarations: they stand in front of it.
    jump = start + once(body, '\tif (cr6.eq) goto loc_82FCD478;\n')
    if not jump < at_call < at_check:
        fail('the loop is not where it is expected')
    call = CALL.replace('\tbool mp3_mix_check = false;  // MP3-PATCH\n', '')
    call = call.replace('\tconst uint32_t mp3_mix_at = l_r11.u32;  // MP3-PATCH\n', '\tmp3_mix_at = l_r11.u32;  // MP3-PATCH\n')
    decl = '\tbool mp3_mix_check = false;  // MP3-PATCH\n\tuint32_t mp3_mix_at = 0;  // MP3-PATCH\n'
    first = '\tREX_CARD_RUN_DECL\n'
    at_decl = start + len(F_HEAD)
    # 2026-12-18, since the sync with the ultimate base at 14672d47: tools/vec_unaligned_loads.py declares its
    # temporaries (`simde__m128i rex_uv0, ...;`, no initialiser) as the function's first line. Our two declarations go
    # after REX_CARD_RUN_DECL as before: still in front of every goto, so no jump crosses them.
    uv = re.match(r'\tsimde__m128i rex_uv\d+(?:, rex_uv\d+)*;\n', text[at_decl:at_decl + 4096])
    if uv:
        at_decl += uv.end()
    if not text.startswith(first, at_decl):
        fail('f_sub_82FCD0E0 does not start with REX_CARD_RUN_DECL')
    at_decl += len(first)
    out = text
    for at, line in sorted([(at_decl, decl), (at_call, call), (at_check, CHECK)], reverse=True):
        out = out[:at] + line + out[at:]
    p = out.find('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    path = os.path.join(gen, 'hot', NAME)
    if not os.path.isfile(path):
        print(f'mp3_patch_voicemix: no app/generated/hot/{NAME} (sub_82FCD0E0 has no bulk copy): nothing to patch; '
              'the voice mix runs as recompiled')
        return 0
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    if MARK in text:
        print(f'mp3_patch_voicemix: {NAME} already patched')
        return 0
    if '--print-sha' in sys.argv:
        print(patch(text, want=False))
        return 0
    if '--check' in sys.argv:
        print(f'mp3_patch_voicemix: {NAME} is NOT patched')
        return 1
    out = patch(text)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(out)
    print(f'mp3_patch_voicemix: {NAME} patched (the voice mix\'s main loop, {out.count(MARK)} lines)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
