#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the cloth's collision with a capsule in its machine copy.

tools/localize_native.py writes a copy of sub_82F75AC8 into its own header (app/generated/hot/n_82F75AC8.h) and one into
the header of every copy that calls it (n_82F59268.h: the one the game runs; the first version of this script changed
only the function's own header, and run VF1 logged no capsule at all). app/generated is the recompiled game and is not
in the repository. This adds lines marked MP3-PATCH to the fast form f_sub_82F75AC8 in each of those headers (the
original statements, o_sub_82F75AC8, stay as they are):

  1. after `#pragma once`: the include of cpu/hot/mp3_cloth_natives.h;
  2. where the capsule is worked out, in front of the test that skips the loop of eights: mpayne3::cloth::Capsule, which
     does every particle or declines; when it ran, the pages are marked if a particle moved and the copy goes on at
     loc_82F76108, after both loops;
  3. after the loops (in front of loc_82F76108's statements): the verify mode's comparison.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_cloth_natives.h. The whole function's generated statements are
checked by their SHA-1 first (the guard's s.Hit / s.Note / s.Stopped left out): if the copy is not the one this was
written for, nothing is written and the script fails. Idempotent: a patched copy is left as it is. tools/post_codegen.py
runs it after the copies are written.

  python tools/mp3_patch_cloth.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when a copy exists and is not patched (writes nothing).
"""
import glob
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'
# 2026-12-18, since the sync with the ultimate base at 14672d47: two forms of the same statements, both understood (it was
# ea3669761ffcd5d5c0bede080f58a0d4812b723a in both headers). What changed against it, and why the patch is still exact:
#   - the two capsule splats (r4 + 116 into v61, r4 + 112 into v60) are loaded into rex_uv0 / rex_uv1 (REX_LOAD_SPLAT, the
#     lvlx's word broadcast as vspltw did) a few statements earlier, with their declaration as the first line. Both
#     loads and both stores into l_v61 / l_v60 still come before the call site, and nothing after loc_82F76108 reads
#     rex_uv0 / rex_uv1: Capsule gets the same radius and length, and the jump skips no load it needs;
#   - the return at loc_82F76108 writes back 30 registers where it wrote 39 (r3, r5, r6, v5, v6, v10-v13 left out by the
#     new liveness); the 30 are a subset of the 39, no write-back sits on the paths the jump bypasses (the two tests of
#     cr6.lt still jump bare) and the jump still lands in front of the return's write-back and REX_CARD_FLUSH. The native
#     still leaves the scratch registers as they were at the call site (app/src/cpu/hot/mp3_cloth_natives.h, "Not
#     reproduced"), now in fewer registers;
#   - n_82F59268.h's copy alone: tools/dot_merge.py's broadcast dot products (REX_DP_SUM(rex_dpN = REX_DP_PRODUCTS(..)),
#     the two merges into v38 / v13 as REX_DP_PAIR2 / REX_DP_QUAD2; rex/ppc/vec_batch2.h: the same bits). v13 (the
#     capsule's first end, an input of Capsule) is still written before the call site; rex_dp0-2 are read only there,
#     rex_dp3-20 (in the loops) by nothing, and nothing after loc_82F76108 reads one. Each lane's sum stays
#     (p0 + p1) + (p2 + p3) of the masked products, i.e. (0 + z) + (y + x): what the native does. The root copy in
#     n_82F75AC8.h keeps simde_mm_dp_ps (its head now starts BANJO_HOT_ROOT_SPEC, which dot_merge.py's function pattern
#     does not take); either form is accepted in either header.
BODY_SHA1S = {
    '7a7dbc2c812c9db628d0863ce891c5d1ca9590c4': 'the hoisted splats and the shorter write-back',
    '8c8538685acaf8cc5f8adc150ed96ccc9ea2dd65': 'the same with tools/dot_merge.py\'s dot products',
}

INCLUDE = '#include "cpu/hot/mp3_cloth_natives.h"  ' + MARK + ' (tools/mp3_patch_cloth.py)\n'
DECL = '\tvoid* mp3_cloth_block = nullptr;  // MP3-PATCH\n\tuint32_t mp3_cloth_at = 0, mp3_cloth_n = 0;  // MP3-PATCH\n'
CALL = '''\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {  // MP3-PATCH
\t\tmp3_cloth_at = (r31.u32 + 16u * l_r10.u32) & ~0xFu;  // MP3-PATCH
\t\tmp3_cloth_n = r30.u32 - l_r10.u32;  // MP3-PATCH
\t\tbool mp3_wrote = false;  // MP3-PATCH
\t\tif (::mpayne3::cloth::Capsule(base, r31.u32, l_r10.s32, r30.s32, &l_v1, &l_v0, &l_v13, &l_v60, &l_v61, &mp3_wrote, &mp3_cloth_block)) {  // MP3-PATCH
\t\t\tif (mp3_wrote) for (uint64_t mp3_p = mp3_cloth_at & ~0xFFFu; mp3_p < uint64_t(mp3_cloth_at) + 16u * mp3_cloth_n; mp3_p += 0x1000u) REX_CARD(uint32_t(mp3_p));  // MP3-PATCH
\t\t\tgoto loc_82F76108;  // MP3-PATCH
\t\t}  // MP3-PATCH
\t}  // MP3-PATCH
'''
CHECK = ('\tif (mp3_cloth_block) [[unlikely]] ::mpayne3::cloth::CapsuleVerifyEnd(REX_RAW_ADDR(mp3_cloth_at), mp3_cloth_n, '
         'mp3_cloth_block);  // MP3-PATCH\n')

# 2026-12-18, since the sync with the ultimate base at 14672d47: in n_82F75AC8.h (the root) the head reads
# "BANJO_HOT_ROOT_SPEC static void ..." (an attribute macro, empty unless banjo_hot_guest.h defines it); this is found inside
# it, and the fingerprint starts at "static" in both headers, as before.
F_HEAD = 'static void f_sub_82F75AC8(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'


def fail(msg):
    sys.exit(f'mp3_patch_cloth: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_cloth_natives.h and the new copy, then fix the anchors)')


def once(body, what):
    if body.count(what) != 1:
        fail(f'{what.strip()!r} is found {body.count(what)} times')
    return body.index(what)


def body_sha(body):
    """The function's statements, without the guard's calls."""
    keep = []
    for line in body.splitlines():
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
        fail('the fast form f_sub_82F75AC8 is not found once')
    end = text.find('\n}\n', start)
    if end < 0:
        fail('the end of f_sub_82F75AC8 is not found')
    body = text[start:end]
    sha = body_sha(body)
    if not want:
        return sha
    if sha not in BODY_SHA1S:
        fail(f'the function\'s statements have SHA-1 {sha}, not one of {", ".join(BODY_SHA1S)}')
    # (two tests of cr6.lt: the first skips the loop of eights, the second the loop of ones)
    at_call = start + once(body, '\tif (!cr6.lt) goto loc_82F7605C;\n')
    at_check = start + once(body, 'loc_82F76108:\n') + len('loc_82F76108:\n')
    # 2026-12-18, since the sync with the ultimate base at 14672d47: REX_CARD_RUN_DECL is no longer the first line (the
    # declarations of rex_uv0, rex_uv1 and, in n_82F59268.h, rex_dp0-20 come first); the patch's variables still go right
    # behind it, in front of every statement (a declaration only: nothing it runs moves).
    at_decl = start + once(body, '\tREX_CARD_RUN_DECL\n') + len('\tREX_CARD_RUN_DECL\n')
    out = text
    for at, line in sorted([(at_decl, DECL), (at_call, CALL), (at_check, CHECK)], reverse=True):
        out = out[:at] + line + out[at:]
    p = out.find('#pragma once\n') + len('#pragma once\n')
    return out[:p] + INCLUDE + out[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    found = 0
    for path in sorted(glob.glob(os.path.join(gen, 'hot', 'n_*.h'))):
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if F_HEAD not in text:
            continue
        found += 1
        name = os.path.basename(path)
        if '--print-sha' in sys.argv:
            print(name, 'patched' if MARK in text else patch(text, want=False))
        elif MARK in text:
            print(f'mp3_patch_cloth: {name} already patched')
        elif '--check' in sys.argv:
            print(f'mp3_patch_cloth: {name} is NOT patched')
            return 1
        else:
            out = patch(text)
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(out)
            print(f'mp3_patch_cloth: {name} patched (the cloth\'s capsule collision, {out.count(MARK)} lines)')
    if not found:
        print('mp3_patch_cloth: no copy of sub_82F75AC8 in app/generated/hot: nothing to patch; the cloth collides as '
              'recompiled')
    return 0


if __name__ == '__main__':
    sys.exit(main())
