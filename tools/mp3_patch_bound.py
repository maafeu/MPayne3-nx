#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the triangles of a mesh bound near a point, in vectors (exact): two calls put into the
recompiled game.

  - app/generated/hot/n_82F22C88.h (a bulk copy of tools/localize_native.py): the walk through the bound's box tree. The
    fast form's first statement becomes mpayne3::bound::Walk, which does it all or declines;
  - the generated sub_82912AA0 (app/generated/renut_recomp.*.cpp; it has no copy): in front of its loop over the
    polygons found, mpayne3::bound::Copy, which makes the records and goes on behind the loop, or declines.

app/src/cpu/hot/mp3_bound_natives.h has the description. With mpayne3_bound_verify both let the original statements run
and compare at their end. Both declare what they call in place: an include in front of these functions would number them
anew and part them from their trained profile (pgo-inplace).

The functions' statements are checked by their SHA-1 first: if they are not the ones this was written for, nothing is
written and the script fails. Idempotent: a patched file is left as it is. tools/post_codegen.py runs it.

  python tools/mp3_patch_bound.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when one of the two exists and is not patched (writes nothing).
"""
import glob
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-BOUND'
NL = '  ' + MARK + '\n'
WALK_PARTS = ('82F22C88', '82F22800', '82F5D8F0', '82F21E18')
# 2026-12-18, since the sync with the ultimate base at 14672d47 (they were dbd6e8e21eed8af53ea3051a288b96a8bed61970 and
# 14006dc1fe20a4f3a261176d9099a61ea3ebd57e). The walk's differences, and why the patch is still exact:
#   - f_sub_82F22C88's head starts BANJO_HOT_ROOT_SPEC (fast_bodies takes it);
#   - the three callees take the root's rex_card_run as a last parameter and neither declare nor flush their own (the
#     root's REX_CARD_RUN_DECL is still its first line and its return still flushes); the native's return path marks
#     with the root's rex_card_run and flushes it, as before;
#   - f_sub_82F22800 is called as a copy (it was a block of t_v temporaries written back to ctx.v6, v10-v13, v52, v58,
#     v61-v63), so the root has vector locals l_v0, v6-v13, v32-v63 and its exit writes back ctx.v50-v56, v58, v61-v63;
#   - the root's register write-backs moved from its return onto the loop's way out (r3, r4, r6-r9 and those vectors,
#     in front of loc_82F22D7C; r5 and r10 no longer); the early way out (no subtree) writes back nothing, its
#     registers being the entry's; the return itself writes back r1 alone. The native's return path, which runs before
#     any of them, still sets r3 (Walked::r3) and leaves r1 as on entry (the original's -176 / +176); the other
#     registers it leaves as they were on entry were already "not reproduced" (all volatile: r4-r10, v0-v13, v32-v63;
#     app/src/cpu/hot/mp3_bound_natives.h). The verify mode's check still reads the local l_r3 in front of the return,
#     which holds on both ways out the r3 the original leaves;
#   - f_sub_82F21E18: one unaligned load hoisted into rex_uv0 (REX_LOAD_UNALIGNED, the lvlx | lvrx it replaces) and the
#     saved r30 / r31 loaded back as REX_LOAD_D_U64_R; the native replaces the whole walk, these included.
# sub_82912AA0's differences: the declarations of rex_uv0-4 / rex_dp0-14 in front of REX_FUNC_PROLOGUE; the two
# memsets of 128 bytes as REX_MEMSET_CONST (tools/inline_memcalls.py); the dot products of the matrix before the loop and
# in it as tools/dot_merge.py's (rex/ppc/vec_batch2.h: the same bits); four unaligned loads and a splat in the loop
# hoisted into rex_uv0-4. None writes what Copy is given (r30, r3, r10, r11, r17, r19, r23, r28, r29, f31, v60, v62, v63:
# the statements from the lwz of r3 at 276 to the addi of r19 are unchanged), the call site and loc_82912ED8 are as
# they were (the jump still skips both the REX_LOOP_INs and the REX_LOOP_OUTs, as the existing blt to loc_82912ED8 does),
# every rex_uv / rex_dp the loop sets is read in the loop, and nothing from loc_82912ED8 on reads one.
WALK_SHA = 'b987d30823da73e83be2d670b9d6e25b9531600d'
COPY_SHA = 'a6a742038b51ae0955b27da971d244a4fb337505'

WALK_DECL = ('namespace mpayne3::bound { struct Walked { uint32_t r3, list, bytes, count; bool check; }; '
             'bool Walk(uint8_t*, uint8_t*, uint32_t, uint32_t, Walked*); '
             'void WalkCheck(uint8_t*, uint8_t*, uint32_t, uint32_t); }' + '  ' + MARK +
             ' (tools/mp3_patch_bound.py; as in cpu/hot/mp3_bound_natives.h)\n')
WALK_AT = '\tREX_CARD_RUN_DECL\n'
WALK_CALL = (
    '\t::mpayne3::bound::Walked mp3_w;' + NL +
    '\tmp3_w.check = false;' + NL +
    '\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {' + NL +
    '\t\tctx.fpscr.enableFlushMode();' + NL +
    '\t\tif (::mpayne3::bound::Walk(base, (uint8_t*)REX_RAW_ADDR(0xE0000000u), ctx.r3.u32, ctx.r4.u32, &mp3_w)) {' + NL +
    '\t\t\tctx.r3.u64 = mp3_w.r3;' + NL +
    '\t\t\tif (mp3_w.bytes != 0) {' + NL +
    '\t\t\t\tfor (uint64_t mp3_p = mp3_w.list & ~0xFFFu; mp3_p < uint64_t(mp3_w.list) + mp3_w.bytes; mp3_p += 0x1000u)'
    ' REX_CARD(uint32_t(mp3_p));' + NL +
    '\t\t\t\tREX_CARD(mp3_w.count);' + NL +
    '\t\t\t}' + NL +
    '\t\t\tREX_CARD_FLUSH();' + NL +
    '\t\t\treturn;' + NL +
    '\t\t}' + NL +
    '\t}' + NL +
    '\tconst uint32_t mp3_q = ctx.r4.u32;' + NL)
WALK_END = re.compile(r'^\t\{ ctx\.r1 = l_r1;[^\n]*REX_CARD_FLUSH\(\); return; \}\n', re.M)
WALK_CHECK = ('\tif (mp3_w.check) ::mpayne3::bound::WalkCheck(base, (uint8_t*)REX_RAW_ADDR(0xE0000000u), mp3_q, '
              'l_r3.u32);' + NL)

COPY_HEAD = 'DEFINE_REX_FUNC(sub_82912AA0) {\n'
COPY_DECL = (
    'namespace mpayne3::bound { struct Triangles { uint32_t bound, list, start, last; int32_t count, end, limit; '
    'uint32_t normal, value; const float *x, *y, *z; uint32_t from, to; bool check; }; '
    'bool Copy(uint8_t*, uint8_t*, Triangles*); void CopyCheck(uint8_t*, uint8_t*); }' + '  ' + MARK +
    ' (tools/mp3_patch_bound.py; as in cpu/hot/mp3_bound_natives.h)\n')
COPY_FIRST = '\tREX_FUNC_PROLOGUE();\n'
COPY_VAR = '\tbool mp3_bound_check = false;' + NL
COPY_AT = '\tr19.s64 = ctx.r9.s64 + -26288;\n\tREX_LOOP_IN(ll_r1, r1l);\n'
COPY_CALL = (
    '\t{' + NL +
    '\t\t::mpayne3::bound::Triangles mp3_t;' + NL +
    '\t\tmp3_t.bound = r30.u32;' + NL +
    '\t\tmp3_t.list = ctx.r3.u32;' + NL +
    '\t\tmp3_t.start = REX_LOAD_U16(ctx.r11.u32 + ctx.r10.u32);' + NL +
    '\t\tmp3_t.last = r28.u32;' + NL +
    '\t\tmp3_t.count = r29.s32 + 1;' + NL +
    '\t\tmp3_t.end = r23.s32 + 1;' + NL +
    '\t\tmp3_t.limit = r17.s32;' + NL +
    '\t\tmp3_t.normal = r19.u32;' + NL +
    '\t\tREX_STORE_D_F32ANY(r1l.u32, 80, f31.f64);' + NL +  # (a slot of the loop's own scratch)
    '\t\tmp3_t.value = REX_LOAD_D_U32(r1l.u32, 80);' + NL +
    '\t\tmp3_t.x = ctx.v63.f32;' + NL +
    '\t\tmp3_t.y = ctx.v62.f32;' + NL +
    '\t\tmp3_t.z = ctx.v60.f32;' + NL +
    '\t\tctx.fpscr.enableFlushMode();' + NL +
    '\t\tif (::mpayne3::bound::Copy(base, (uint8_t*)REX_RAW_ADDR(0xE0000000u), &mp3_t)) {' + NL +
    '\t\t\tfor (uint64_t mp3_p = mp3_t.from & ~0xFFFu; mp3_p < mp3_t.to; mp3_p += 0x1000u) REX_CARD(uint32_t(mp3_p));' +
    NL +
    '\t\t\tgoto loc_82912ED8;' + NL +
    '\t\t}' + NL +
    '\t\tmp3_bound_check = mp3_t.check;' + NL +
    '\t}' + NL)
COPY_END = 'loc_82912ED8:\n'
COPY_CHECK = ('\tif (mp3_bound_check) ::mpayne3::bound::CopyCheck(base, (uint8_t*)REX_RAW_ADDR(0xE0000000u));' + NL)


def fail(msg):
    sys.exit(f'mp3_patch_bound: {msg}; this is not the code the patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_bound_natives.h and the new code, then fix the anchors)')


def function(text, head):
    if text.count(head) != 1:
        fail(f'{head.strip()[:70]}... is not found once')
    start = text.index(head) + len(head)
    end = text.find('\n}\n', start)
    if end < 0:
        fail(f'the end of {head.strip()[:70]}... is not found')
    return start, text[start:end + 1]


def sha(bodies):
    keep = []
    for body in bodies:
        for line in body.splitlines():
            line = line.strip()
            if line and not line.startswith('//') and not line.startswith('s.Hit('):
                keep.append(re.sub(r'\s+', ' ', line))
    return hashlib.sha1('\n'.join(keep).encode()).hexdigest()


def once(body, what, name):
    if body.count(what) != 1:
        fail(f'{name} is not found once')
    return body.index(what)


def fast_bodies(text):
    out = []
    for name in WALK_PARTS:
        # 2026-12-18, since the sync with the ultimate base at 14672d47: the root's head starts BANJO_HOT_ROOT_SPEC (an
        # attribute macro, empty unless banjo_hot_guest.h defines it); the statements fingerprinted are the same lines.
        m = re.search(r'^(?:BANJO_HOT_ROOT_SPEC |\[\[gnu::always_inline\]\] )?static (?:inline )?void f_sub_%s\([^\n]*\) \{\n'
                      % name, text, re.M)
        if not m:
            fail(f'the fast form f_sub_{name} is not found')
        out.append(function(text, m.group(0)))
    return out


def patch_walk(text):
    bodies = fast_bodies(text)
    got = sha([b for _, b in bodies])
    if '--print-sha' in sys.argv:
        print('walk', got)
        return text
    if got != WALK_SHA:
        fail(f'the walk\'s statements have SHA-1 {got}, not {WALK_SHA}')
    start, body = bodies[0]
    at = once(body, WALK_AT, 'the walk\'s first statement') + len(WALK_AT)
    ends = WALK_END.findall(body)
    if len(ends) != 1:
        fail(f'the walk returns {len(ends)} times')
    end = body.index(ends[0])
    body2 = body[:at] + WALK_CALL + body[at:end] + WALK_CHECK + body[end:]
    text = text[:start] + body2 + text[start + len(body):]
    space = 'namespace banjo::hot::n_82F22C88 {\n'
    if text.count(space) != 1:
        fail('the copy\'s namespace does not open once')
    return text.replace(space, WALK_DECL + space)


def patch_copy(text):
    start, body = function(text, COPY_HEAD)
    got = sha([body])
    if '--print-sha' in sys.argv:
        print('copy', got)
        return text
    if got != COPY_SHA:
        fail(f'sub_82912AA0\'s statements have SHA-1 {got}, not {COPY_SHA}')
    first = once(body, COPY_FIRST, 'the prologue') + len(COPY_FIRST)
    at = once(body, COPY_AT, 'the loop\'s entry') + COPY_AT.index('\n') + 1
    end = once(body, COPY_END, 'the loop\'s end') + len(COPY_END)
    body2 = body[:first] + COPY_VAR + body[first:at] + COPY_CALL + body[at:end] + COPY_CHECK + body[end:]
    return (text[:start - len(COPY_HEAD)] + COPY_DECL + COPY_HEAD + body2 + text[start + len(body):])


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    files = []
    walk = os.path.join(gen, 'hot', 'n_82F22C88.h')
    if os.path.isfile(walk):
        files.append((walk, patch_walk))
    else:
        print('mp3_patch_bound: no n_82F22C88.h (no bulk copy): the walk is not patched')
    for path in sorted(glob.glob(os.path.join(gen, 'renut_recomp.*.cpp'))):
        with open(path, encoding='utf-8', newline='') as f:
            if COPY_HEAD in f.read():
                files.append((path, patch_copy))
                break
    else:
        fail('no renut_recomp.*.cpp defines sub_82912AA0')
    out, missing = [], 0
    for path, patch in files:
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if MARK in text:
            print(f'mp3_patch_bound: {os.path.basename(path)} already patched')
        elif '--check' in sys.argv:
            print(f'mp3_patch_bound: {os.path.basename(path)} is NOT patched')
            missing = 1
        else:
            out.append((path, text, patch(text)))
    for path, text, new in out:
        if new == text:
            continue
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(new)
        print(f'mp3_patch_bound: {os.path.basename(path)} patched')
    return missing


if __name__ == '__main__':
    sys.exit(main())
