#!/usr/bin/env python3
"""MPayne3-nx (2026-12-16): the occlusion test's depth walk ends when its answer is known (exact).

app/src/mpayne3_depth_walk.cpp has the why and the setting (mpayne3_depth_walk). The walk (sub_822BD0C0) is inlined into
the machine copies app/generated/hot/n_82952F10.h and n_82952D80.h (the scene's objects: the answer is whether ANY lane
is set) and n_8240FA28.h and n_822BD800.h (through sub_822BD588: whether EVERY lane is). In their fast form:

  - all four: no walk for a negative depth (the callers OR the answer with "0 > depth");
  - the first two: the walk ends after the round that sets a lane.

Each change is on a line that is there already and adds no branch: gcc knows a trained function by its line and by its
control flow. The walk's and the caller's statements are checked by their SHA-1 first; if they are not the ones this was
written for, nothing is written and the script fails. Idempotent. tools/post_codegen.py runs it.

  python tools/mp3_patch_depth_walk.py [--gen <generated folder>] [--check | --restore | --print-sha]

--check: exit 1 when one of the copies exists and is not patched (writes nothing).
"""
import argparse
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '  // MP3-DEPTH-WALK (tools/mp3_patch_depth_walk.py)'
# copy: (the walk's caller in it, whether ANY lane is the answer)
COPIES = {'n_82952F10.h': ('82952D80', True), 'n_82952D80.h': ('82952D80', True),
          'n_8240FA28.h': ('822BD588', False), 'n_822BD800.h': ('822BD588', False)}
# 2026-12-18, since the sync with the ultimate base at 14672d47 (before: 822BD0C0 dbe38fb3..., 82952D80 67e4b29d... /
# 95bfa112..., 822BD588 5d03ab5e...). Every difference was read (out/patchfix_D) and none touches what this patch
# changes or reads:
#   - the walk, in all four copies: REX_CARD_RUN_DECL gone (callee copies now take the root's rex_card_run as a
#     parameter) and its return no longer says REX_CARD_FLUSH() (the root flushes). The walk makes no card mark (its one
#     guest store is the stack temporary at r1-16, before the entry test, as before); its other statements, the three
#     lines changed here (ENTRY, ROUND, ROWS), their labels, and the registers read and written (l_v12, l_v54..l_v57, ctr,
#     cr6, cr0; the vectors still parameters of the same names) are the same. The patch adds no jump: every exit still
#     goes through loc_822BD2FC to the one return, and the walk has no write-back on any path;
#   - the callers 82952D80 and 822BD588: base-made vector-load hoisting (rex_uv0/rex_uv1 = REX_LOAD_SPLAT(temp.u32) for
#     a vspltw of an lvlx), REX_LOAD_D_U64_R for the restored r30/r31, rex_card_run in calls (argument lists are not
#     fingerprinted), BANJO_HOT_ROOT_SPEC on the root's head, no card flush in a callee's return. In the root
#     (n_82952D80.h) the walk's call lost its t_ temporaries: r6, v0, v10-v12 and v32-v53 are now the root's locals and
#     are written back at its return with v54-v63 (before: r6, v0, v10-v12 right after the call; v32-v63 not at all).
#     These are volatile registers whose values the cut walk leaves different, the same kind as the r7/r9/r10 the old
#     root already wrote back: app/src/mpayne3_depth_walk.cpp, "Not reproduced: what the walk leaves in volatile
#     registers besides the answer, which neither caller reads". The answer (v1) and what the callers do with it are
#     unchanged.
SHA = {'822BD0C0': ('c110ca439f131e82b91ecffa7e29ceb30c6fe8bf',),
       # (n_82952D80.h holds its own function: its registers are stored at the end)
       '82952D80': ('62692e0c80bf8a7dcb70501e1345c4c872dc8ace', 'ac876a11061d2e3c30ee638026ef9ff12673eb32'),
       '822BD588': ('01589a8f6aebc546a0b35ca091abeb33b9699cc0',)}

ENTRY = '\tif (!cr6.lt) goto loc_822BD2FC;\n'
ROUND = '\tif (ctr.u32 != 0) goto loc_822BD284;\n'
ROWS = '\tif (!cr0.eq) goto loc_822BD23C;\n'
LOW = 'simde_mm_cvtsi128_si64'
ENTRY_NEW = ('\tuint32_t mp3_any = 0; const uint32_t mp3_on = ::mpayne3::depth_walk::g_on; '
             f'cr6.lt &= uint8_t(uint32_t({LOW}(simde_mm_castps_si128(simde_mm_cmpgt_ps(simde_mm_setzero_ps(), '
             'simde_mm_load_ps(l_v12.f32)))) == 0) | (mp3_on ^ 1u)); (void)mp3_any; ' + ENTRY.strip() + MARK + '\n')
ROUND_NEW = ('\t{ const simde__m128i mp3_or = simde_mm_or_si128(simde_mm_or_si128('
             'simde_mm_load_si128((simde__m128i*)l_v54.u8), simde_mm_load_si128((simde__m128i*)l_v55.u8)), '
             'simde_mm_or_si128(simde_mm_load_si128((simde__m128i*)l_v56.u8), '
             'simde_mm_load_si128((simde__m128i*)l_v57.u8))); '
             f'mp3_any = uint32_t({LOW}(simde_mm_or_si128(mp3_or, simde_mm_unpackhi_epi64(mp3_or, mp3_or))) != 0) & mp3_on; '
             'ctr.u64 &= uint64_t(mp3_any) - 1; } ' + ROUND.strip() + MARK + '\n')
ROWS_NEW = '\tcr0.eq |= uint8_t(mp3_any); ' + ROWS.strip() + MARK + '\n'
SPACE = re.compile(r'^namespace banjo::hot::n_[0-9A-F]{8} \{\n', re.M)
DECL = 'namespace mpayne3::depth_walk { extern uint32_t g_on; } '


def fail(msg):
    sys.exit(f'mp3_patch_depth_walk: {msg}; this is not the code the patch was written for: nothing written '
             f'(read app/src/mpayne3_depth_walk.cpp and the new code, then fix the anchors)')


def body_of(text, name, where):
    # 2026-12-18, since the sync with the ultimate base at 14672d47: a root's fast form starts with BANJO_HOT_ROOT_SPEC
    # (empty, or [[gnu::always_inline]] inline in place); only the head's spelling, the statements are fingerprinted below.
    m = re.search(r'^(?:BANJO_HOT_ROOT_SPEC )?(?:\[\[gnu::always_inline\]\] )?static (?:inline )?void f_sub_%s\([^\n]*\) \{\n'
                  % name, text, re.M)
    if not m:
        fail(f'the fast form f_sub_{name} is not found in {where}')
    end = text.find('\n}\n', m.end())
    if end < 0:
        fail(f'the end of f_sub_{name} is not found in {where}')
    return m.end(), end + 1


def sha(body):
    # The statements without comments, block counts and the argument lists of calls to other copies (they differ from
    # copy to copy: which registers are locals).
    keep = []
    for line in body.splitlines():
        line = re.sub(r'\s*//.*$', '', line).strip()
        if not line or re.fullmatch(r's\.Hit\(\d+\);', line):
            continue
        line = re.sub(r'f_sub_([0-9A-F]{8})\(.*', r'f_sub_\1', line)
        keep.append(re.sub(r'\s+', ' ', line))
    return hashlib.sha1('\n'.join(keep).encode()).hexdigest()


def swap(text, span, old, new, where):
    start, end = span
    body = text[start:end]
    if body.count(old) != 1:
        fail(f'"{old.strip()}" is found {body.count(old)} times in the walk of {where}')
    body = body.replace(old, new)
    return text[:start] + body + text[end:], (start, start + len(body))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', default=os.path.join(ROOT, 'app', 'generated'))
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--print-sha', action='store_true')
    a = ap.parse_args()
    out, bad = [], []
    for name, (caller, any_lane) in COPIES.items():
        path = os.path.join(a.gen, 'hot', name)
        if not os.path.isfile(path):
            print(f'mp3_patch_depth_walk: no {name} (no such copy): not patched')
            continue
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        pairs = [(ENTRY, ENTRY_NEW)] + ([(ROUND, ROUND_NEW), (ROWS, ROWS_NEW)] if any_lane else [])
        patched = MARK in text
        if a.check:
            if not patched:
                bad.append(name)
            continue
        if patched:
            if not a.restore:
                print(f'mp3_patch_depth_walk: {name} already patched')
                continue
            span = body_of(text, '822BD0C0', name)
            for old, new in pairs:
                text, span = swap(text, span, new, old, name)
            if text.count(DECL) != 1:
                fail(f'{name}: the declaration is not found once')
            text = text.replace(DECL, '')
            out.append((path, text, 'restored'))
            continue
        if a.restore:
            continue
        for part in ('822BD0C0', caller):
            s, e = body_of(text, part, name)
            got = sha(text[s:e])
            if a.print_sha:
                print(name, part, got)
            elif got not in SHA[part]:
                fail(f'{name}: the statements of {part} have SHA-1 {got}, not {SHA[part][0]}')
        if a.print_sha:
            continue
        calls = re.findall(r'\bf_sub_822BD0C0\(ctx', text)
        if len(calls) != 1:
            fail(f'{name}: the walk is called {len(calls)} times, not once')
        span = body_of(text, '822BD0C0', name)
        for old, new in pairs:
            text, span = swap(text, span, old, new, name)
        spaces = SPACE.findall(text)
        if len(spaces) != 1:
            fail(f"{name}: the copy's namespace does not open once")
        out.append((path, text.replace(spaces[0], DECL + spaces[0]), 'patched'))
    if a.check:
        print('mp3_patch_depth_walk: ' + (f'not patched: {", ".join(bad)}' if bad else 'all copies patched'))
        sys.exit(1 if bad else 0)
    for path, text, what in out:
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(text)
        print(f'mp3_patch_depth_walk: {os.path.basename(path)} {what}')


if __name__ == '__main__':
    main()
