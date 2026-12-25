#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the reverb's channel in its machine copy.

app/generated/hot/n_82C28858.h is tools/localize_native.py's bulk copy of sub_82C28858 (app/generated is the recompiled
game and is not in the repository), already changed by tools/mp3_patch_reverb.py. This adds lines marked MP3-CHANNEL to
its fast form f_sub_82C28858 (the original statements, o_sub_82C28858, stay as they are):

  1. where an enabled channel starts: mpayne3::audio::ReverbChannel, which runs the whole channel or declines; when it
     ran, the four scratch registers the next channel reads are set and the copy goes on at loc_82C292DC;
  2. where a channel ends (loc_82C292CC): the verify mode's comparison.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_audio_natives.h. The channel's generated statements are
checked by their SHA-1 first: if the copy is not the one this was written for, nothing is written and the script fails.
Idempotent: a patched copy is left as it is. tools/post_codegen.py runs it after mp3_patch_reverb.py.

  python tools/mp3_patch_reverb_channel.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when the copy exists and is not patched (writes nothing).
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-CHANNEL'
NAME = 'n_82C28858.h'
# 2026-12-18, since the sync with the ultimate base at 14672d47 (taken after tools/mp3_patch_reverb.py, whose 31 lines
# are the same as before): was ac980bb9843e93dbc42faac6eff7724f7911daa2. Every difference, and why the call is still
# exact:
#   - a new first line, the declaration of the temporaries rex_uv0 .. rex_uv10 (DECL goes after REX_CARD_RUN_DECL, now
#     the second line: patch());
#   - eleven splats hoisted: "rex_uvN = REX_LOAD_SPLAT(temp.u32);" after each lvlx of the same address, and the store
#     that took the lvlx's word 0 (shuffle 0xFF) now stores rex_uvN, the same word splatted. rex_uv0 .. rex_uv2 make
#     v50, v5 and v12 before the channel loop (ReverbChannel reads them through mp3_v as before); rex_uv3 .. rex_uv10
#     are loaded and used only inside the channel, between CALL_AT and loc_82C292CC, the stretch the call's goto
#     skips, so no read of one comes after loc_82C292DC (each pass of the loop loads them again before its stores);
#   - the return's "ctx.r3 = l_r3" moved onto the loop's fall-through, after "if (!cr0.eq) goto loc_82C28988;" (the
#     early exit to loc_82C29300 has l_r3 unchanged): it is after loc_82C292DC, so the call's goto still passes it,
#     and nothing the skipped channel writes reaches ctx otherwise (no write-back sits between CALL_AT and
#     loc_82C292DC but the traps' own, on their way out). The four registers the call sets (r11, r4, r8, r9) and the
#     label it jumps to are the same lines as before; no card mark was removed in this function and it calls no copy
#     (no rex_card_run argument): ReverbChannel marks its pages through REX_CARD as before.
BODY_SHA1 = 'b687e12cf9318f7e25c9336c125d06366d49d2ed'

INCLUDE = '#include "cpu/hot/mp3_audio_natives.h"  ' + MARK + ' (tools/mp3_patch_reverb_channel.py)\n'
DECL = '\tbool mp3_rc_check = false;  // MP3-CHANNEL\n'
CALL = '''\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {  // MP3-CHANNEL
\t\tctx.fpscr.enableFlushMode();  // MP3-CHANNEL (as in the loops)
\t\tconst void* const mp3_v[10] = {&l_v62, &l_v63, &l_v61, &l_v60, &l_v59, &l_v12, &l_v13, &l_v8, &l_v5, &l_v50};  // MP3-CHANNEL
\t\tif (::mpayne3::audio::ReverbChannel(base, l_r3.u32, l_r11.u32, l_r6.u32, r20.u32, l_r5.u32 + 4u * r19.u32, r25.u32, mp3_v, &mp3_rc_check, [&](uint32_t p) { REX_CARD(p); })) {  // MP3-CHANNEL
\t\t\tl_r11.s64 = l_r11.s64 + 4;  // MP3-CHANNEL
\t\t\tl_r4.s64 = 12;  // MP3-CHANNEL
\t\t\tl_r8.s64 = 4;  // MP3-CHANNEL
\t\t\tl_r9.s64 = 8;  // MP3-CHANNEL
\t\t\tgoto loc_82C292DC;  // MP3-CHANNEL
\t\t}  // MP3-CHANNEL
\t}  // MP3-CHANNEL
'''
CHECK = '\tif (mp3_rc_check) [[unlikely]] { mp3_rc_check = false; ::mpayne3::audio::ReverbChannelVerifyEnd(); }  // MP3-CHANNEL\n'

HEAD = 'static void f_sub_82C28858(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'
# 2026-12-18, since the sync with the ultimate base at 14672d47: the body starts with the rex_uv temporaries'
# declaration, then REX_CARD_RUN_DECL; DECL still goes right after REX_CARD_RUN_DECL, ahead of every statement and
# every goto (it only declares the verify flag).
DECL_AT = re.compile(r'(?:\tsimde__m128i rex_uv\d+(?:, rex_uv\d+)*;\n)?\tREX_CARD_RUN_DECL\n')
CALL_AT = '\tif (cr6.eq) goto loc_82C292DC;\n'  # (2026-12-18: unchanged by the sync; no write-back on this jump)
CHECK_AT = 'loc_82C292CC:\n'


def fail(msg):
    sys.exit(f'mp3_patch_reverb_channel: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_audio_natives.h and the new copy, then fix the anchors)')


def body_of(text):
    if text.count(HEAD) != 1:
        fail('the fast form f_sub_82C28858 is not found once')
    start = text.index(HEAD) + len(HEAD)
    end = text.find('\n}\n', start)
    if end < 0:
        fail('the end of f_sub_82C28858 is not found')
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
    decl = DECL_AT.match(body)
    if not decl or body.count('\tREX_CARD_RUN_DECL\n') != 1 or body.count(CALL_AT) != 1 or body.count(CHECK_AT) != 1:
        fail('an anchor is not found once')
    out = text
    for at, line in sorted([(start + decl.end(), DECL), (start + body.index(CALL_AT) + len(CALL_AT), CALL),
                            (start + body.index(CHECK_AT) + len(CHECK_AT), CHECK)], reverse=True):
        out = out[:at] + line + out[at:]
    p = out.find('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    path = os.path.join(gen, 'hot', NAME)
    if not os.path.isfile(path):
        print(f'mp3_patch_reverb_channel: no app/generated/hot/{NAME} (sub_82C28858 has no bulk copy): nothing to patch')
        return 0
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    if MARK in text:
        print(f'mp3_patch_reverb_channel: {NAME} already patched')
        return 0
    if '--print-sha' in sys.argv:
        print(body_sha(body_of(text)[1]))
        return 0
    if '--check' in sys.argv:
        print(f'mp3_patch_reverb_channel: {NAME} is NOT patched')
        return 1
    out = patch(text)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(out)
    print(f'mp3_patch_reverb_channel: {NAME} patched (the reverb\'s channel, {out.count(MARK)} lines)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
