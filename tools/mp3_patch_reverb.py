#!/usr/bin/env python3
"""MPayne3-nx (2026-12-05): the reverb's matrix products in its machine copy.

app/generated/hot/n_82C28858.h is tools/localize_native.py's bulk copy of sub_82C28858, the audio mixer's reverb
(app/generated is the recompiled game and is not in the repository). This changes lines of the copy's fast form
f_sub_82C28858 (the original statements, o_sub_82C28858, stay as they are), each marked MP3-PATCH, without adding or
removing a line (so every other function of the file keeps its lines, and with them its PGO profile):

  1. the blank line just before the namespace, after the declarations (until the sync of 2026-12-18 the blank line
     after the header's only #ifndef block, BANJO_HOT_NATIVE_SPEC; that one is tools/fixed_ctx.py's now): the include
     of cpu/hot/mp3_audio_natives.h;
  2. the function's first local (l_f0): the flag and the products' vector, declared after it on its line;
  3. loc_82C28CF0's REX_LOOP_BARRIER_W(): mpayne3::audio::ReverbDotsPrepare, before each pass of the delay-line loop;
  4. in the delay-line loop (loc_82C28D08), for each of its four delay lines: the dot product with row v63 makes all
     four products at once when the flag is set (mpayne3::audio::ReverbDots, v58 = its lane 0), the other three dot
     products and the two permutes run only when it is not, and the merge takes the products' vector when it is.

Why it is exact, and what is declined: app/src/cpu/hot/mp3_audio_natives.h. Every block is checked first (the row
names, the permutes' sources and controls, the merge, that nothing between the first product and the merge writes a
row, the input or a control, and that each register left unwritten is written again before it is read anywhere
else in the function); if the copy is not the one this was written for, nothing is written and the script fails.
Idempotent: a patched copy is left as it is. tools/post_codegen.py runs it after mp3_patch_limiter.py.

  python tools/mp3_patch_reverb.py [--gen <generated folder>] [--check]

--check: exit 1 when the copy exists and is not patched (writes nothing).
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'
NAME = 'n_82C28858.h'

F_HEAD = 'static void f_sub_82C28858(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'
# 2026-12-18, since the sync with the ultimate base at 14672d47: the header has two more #ifndef blocks after
# BANJO_HOT_NATIVE_SPEC's (BANJO_HOT_ROOT_SPEC, BANJO_HOT_ROOT_IN_SYMBOL), then a blank line, REX_EXTERN(sub_82C28858);
# and a blank line before the namespace. The include takes the blank line before the namespace, still at file scope
# (patch() checks it), so the file keeps its line count as before.
SPEC_END = '#define BANJO_HOT_ROOT_IN_SYMBOL 0\n#endif\n'
SPACE = 'namespace banjo::hot::n_82C28858 {'
# 2026-12-18, since the sync with the ultimate base at 14672d47: the base's vector-load hoisting declares its
# temporaries on a new first line of the body, before REX_CARD_RUN_DECL. They are new locals of their own, each loaded
# from guest memory (the address of the lvlx before it) and stored whole into one l_v register in the same straight
# stretch outside the delay-line loop: no line this patch changes reads or writes them, and the checks, which follow
# the l_v registers, see each such store as a whole-vector write, as the shuffle it replaced was.
UV_DECL = re.compile(r'\tsimde__m128i rex_uv\d+(?:, rex_uv\d+)*;')
# 2026-12-18, since the sync with the ultimate base at 14672d47: that hoisting keeps each replaced statement as a
# trailing "// was: <old statement>" comment, which names registers the line no longer reads (and the one it writes).
# The checks below look at the statements alone: a comment is not code, and counting its names as reads made the
# unwritten-register check refuse (the copy's line 355, "l_v47 = rex_uv5  // was: l_v47 = splat(l_v56)", taken as
# a read of l_v47, which block 2 leaves unwritten; the statement only writes it, as the old one did). The lines the
# change itself rewrites carry no such comment (patch() checks).
WAS = re.compile(r'  // was: .*$')
INCLUDE = '#include "cpu/hot/mp3_audio_natives.h"  ' + MARK + ' (tools/mp3_patch_reverb.py)'
FIRST_LOCAL = '\tPPCRegister l_f0 = ctx.f0;'
DECLS = ' int mp3_rv = 0; simde__m128 mp3_d = simde_mm_setzero_ps();  ' + MARK  # 0 off, 1 on, 2 on and checked
PASS = 'loc_82C28CF0:\n\tREX_LOOP_BARRIER_W();'
PREPARE = ' mp3_rv = ::mpayne3::audio::ReverbDotsPrepare(l_v6.u32, l_v7.u32);  ' + MARK
LOOP = 'loc_82C28D08:\n'
LOOP_END = '\tif (ctr.u32 != 0) goto loc_82C28D08;\n'

DP = re.compile(r'\tsimde_mm_store_ps\(l_(v\d+)\.f32, simde_mm_dp_ps\(simde_mm_load_ps\(l_(v\d+)\.f32\), '
                r'simde_mm_load_ps\(l_(v\d+)\.f32\), 0xFF\)\);\n')
PERM = re.compile(r'\tsimde_mm_store_si128\(\(simde__m128i\*\)l_(v\d+)\.u8, rex::ppc::simde_mm_perm_epi8_\('
                  r'simde_mm_load_si128\(\(simde__m128i\*\)l_(v\d+)\.u8\), simde_mm_load_si128\(\(simde__m128i\*\)l_(v\d+)'
                  r'\.u8\), simde_mm_load_si128\(\(simde__m128i\*\)l_(v\d+)\.u8\)\)\);\n')
MERGE = re.compile(r'\tsimde_mm_store_si128\(\(simde__m128i\*\)l_(v\d+)\.u32, simde_mm_unpackhi_epi32\('
                   r'simde_mm_load_si128\(\(simde__m128i\*\)l_(v\d+)\.u32\), simde_mm_load_si128\(\(simde__m128i\*\)'
                   r'l_(v\d+)\.u32\)\)\);\n')
ROWS = ('v63', 'v60', 'v61', 'v59')


def fail(msg):
    sys.exit(f'mp3_patch_reverb: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_audio_natives.h and the new copy, then fix the anchors)')


LABEL = re.compile(r'(loc_[0-9A-F]+):')
GOTO = re.compile(r'\bgoto (loc_[0-9A-F]+);')


def store_prefix(name):
    return re.compile(r'\tsimde_mm_store_(ps|si128)\((\(simde__m128i\*\))?' + name + r'\.(f32|u8|u32), ')


def writes(line, reg, name=None):
    """The line stores a whole vector into l_<reg> (or the local `name`, a regex) after reading what it reads."""
    return store_prefix(name or 'l_' + reg).match(line) is not None


def mentions(line, reg, name=None):
    return re.search(r'\b' + (name or 'l_' + reg) + r'\b', line) is not None


def uses(line, reg, name=None):
    """The line may read l_<reg> (or `name`): any mention but the destination of a whole-vector store (a partial
    write, or any other form, counts as a read: the check is conservative)."""
    m = store_prefix(name or 'l_' + reg).match(line)
    return mentions(line[m.end():] if m else line, reg, name)


def reads_only(line, reg):
    """Every mention of l_<reg> in the line is a load of it (simde_mm_load_ps / _si128 of the whole register)."""
    rest = re.sub(r'simde_mm_load_(ps|si128)\((\(simde__m128i\*\))?l_' + reg + r'\.(f32|u8|u32)\)', '', line)
    return not mentions(rest, reg)


def flow(lines, f0, f1):
    """Each body line's successors: the next line unless it is an unconditional goto or return, and its goto's label."""
    labels = {m.group(1): i for i in range(f0, f1) if (m := LABEL.fullmatch(lines[i]))}
    succ = {}
    for i in range(f0, f1):
        line = lines[i]
        if re.search(r'\b(switch|longjmp|setjmp|__builtin_unreachable)\b|\[\[fallthrough\]\]', line):
            fail(f'line {i + 1} has control flow the check does not model')
        nxt = [] if (line.startswith('\tgoto ') or line == '\treturn;') else ([i + 1] if i + 1 < f1 else [])
        for g in GOTO.findall(line):
            if g not in labels:
                fail(f'line {i + 1} jumps to {g}, outside f_sub_82C28858')
            nxt.append(labels[g])
        succ[i] = nxt
    return succ


COPY = re.compile(r'\tREX_LOOP_(IN|OUT)\((ll_v\d+), (l_v\d+)\);|\tREX_LOOP_LOCAL\(PPCVRegister, (ll_v\d+), (l_v\d+)\);')


def reached_reads(succ, lines, w, reg, alias):
    """The lines that may read the value line w writes into l_<reg>. tools/loop_locals.py's loop locals ll_<reg>:
    with alias (REX_LOOP_LOCALS_OFF), ll_<reg> is l_<reg> and REX_LOOP_IN / OUT / LOCAL do nothing; without it they are
    whole copies (IN and LOCAL: ll = l, OUT: l = ll), which the value goes through (a copy that reads it is not a read:
    the copy's destination is followed)."""
    seen, out = set(), set()
    todo = [(s, 'l_' + reg) for s in succ[w]]
    while todo:
        i, name = todo.pop()
        if (i, name) in seen:
            continue
        seen.add((i, name))
        line = lines[i]
        c = COPY.fullmatch(line)
        if c:
            dst, src = (c.group(3), c.group(2)) if c.group(1) == 'OUT' else (c.group(2) or c.group(4), c.group(3) or c.group(5))
            if alias or name not in (dst, src):
                todo.extend((s, name) for s in succ[i])
            elif name == src:
                todo.extend((s, n) for s in succ[i] for n in (src, dst))
            continue  # name == dst: the copy overwrites it
        pattern = 'l{1,2}_' + reg if alias else name
        if uses(line, reg, pattern):
            out.add(i)
        if not writes(line, reg, pattern):
            todo.extend((s, name) for s in succ[i])
    return out


def patch(text):
    raw = text.split('\n')
    lines = [WAS.sub('', line) for line in raw]  # the statements alone (WAS); the output is made from raw
    k = text.find(SPEC_END)
    if k < 0 or text.count(SPEC_END) != 1:
        fail('the BANJO_HOT_ROOT_IN_SYMBOL block is not found once')
    after_spec = text[:k + len(SPEC_END)].count('\n')  # the index of the line after the block
    space = [i for i, line in enumerate(lines) if line == SPACE]
    if len(space) != 1 or space[0] <= after_spec:
        fail('the namespace line is not found once after the BANJO_HOT_ROOT_IN_SYMBOL block')
    # 2026-12-18 (the sync with the ultimate base at 14672d47; its tools/fixed_ctx.py, game-code idea 267): the include
    # takes the blank line just before the namespace, after REX_EXTERN(sub_82C28858);. The blank line after the blocks
    # is fixed_ctx's: its include of rex/ppc/fixed_ctx_on.h takes the empty line in front of a copy's first declaration
    # and the step stops where there is none. mp3_audio_natives.h comes in first anyway, behind "#pragma once"
    # (tools/mp3_patch_reverb_channel.py), and names no `ctx` (the macro fixed_ctx_on.h defines) outside a comment.
    spec_line = space[0] - 1
    if lines[spec_line] != '' or not lines[spec_line - 1].startswith('REX_EXTERN('):
        fail('the line before the namespace is not a blank one after the declarations')
    if any(lines[i].startswith(('namespace', '{', '}')) for i in range(spec_line)):
        fail('the line before the namespace is not at file scope')
    start = text.find(F_HEAD)
    if start < 0 or text.count(F_HEAD) != 1:
        fail('the fast form f_sub_82C28858 is not found once')
    f0 = text[:start].count('\n') + 1  # the function's first body line
    f1 = f0
    while f1 < len(lines) and lines[f1] != '}':
        f1 += 1
    if f1 >= len(lines):
        fail('the end of f_sub_82C28858 is not found')
    body = list(range(f0, f1))
    # 2026-12-18, since the sync with the ultimate base at 14672d47: an optional first line, the rex_uv temporaries'
    # declaration (UV_DECL), then REX_CARD_RUN_DECL and l_f0 as before; the flag and the products' vector still go on
    # l_f0's line, ahead of every statement and every goto.
    d0 = f0 + 1 if UV_DECL.fullmatch(lines[f0]) else f0
    if lines[d0] != '\tREX_CARD_RUN_DECL' or lines[d0 + 1] != FIRST_LOCAL:
        fail('f_sub_82C28858 does not start with REX_CARD_RUN_DECL and l_f0 (after the rex_uv declaration, if any)')
    pass_at = [i for i in body if lines[i] == 'loc_82C28CF0:']
    if len(pass_at) != 1:
        fail('loc_82C28CF0 is not found once')
    barrier = [i for i in range(pass_at[0] + 1, pass_at[0] + 3) if lines[i] == '\tREX_LOOP_BARRIER_W();']
    if len(barrier) != 1 or any(not re.fullmatch(r'\ts\.Hit\(\d+\);', lines[i])
                                for i in range(pass_at[0] + 1, barrier[0])):
        fail('loc_82C28CF0 is not followed by its REX_LOOP_BARRIER_W()')
    loop0 = [i for i in body if lines[i] == 'loc_82C28D08:']
    loop1 = [i for i in body if lines[i] + '\n' == LOOP_END]
    if len(loop0) != 1 or len(loop1) != 1 or loop1[0] < loop0[0]:
        fail('the delay-line loop (loc_82C28D08 .. its goto) is not found once')
    lo, hi = loop0[0] + 1, loop1[0]
    loop = list(range(lo, hi))
    for c in ROWS:
        if any(mentions(lines[i], c) and not reads_only(lines[i], c) for i in loop):
            fail(f'the loop writes l_{c} (a row)')
    for c in ('v6', 'v7'):  # the controls ReverbDotsPrepare checked, from the check to the loop's end
        if any(mentions(lines[i], c) and not reads_only(lines[i], c) for i in range(barrier[0] + 1, hi)):
            fail(f'l_{c} (a permute control) is written after loc_82C28CF0')
    edits = {}
    removed_defs = []  # (block, line, register) of each write the change skips
    removed = set()  # the lines the change skips (and the merges, which it replaces)
    firsts = [i for i in loop if (m := DP.fullmatch(lines[i] + '\n')) and m.group(2) == 'v63']
    if len(firsts) != 4:
        fail(f'{len(firsts)} dot products with row v63 in the loop (4 expected)')
    for n, i0 in enumerate(firsts):
        m = DP.fullmatch(lines[i0] + '\n')
        if m.group(1) != 'v58':
            fail(f'block {n}: the row v63 product goes to l_{m.group(1)}, not l_v58')
        x = m.group(3)
        end = firsts[n + 1] if n + 1 < 4 else hi
        span = list(range(i0 + 1, end))
        dest = {}
        dps = []
        for i in span:
            d = DP.fullmatch(lines[i] + '\n')
            if d and d.group(3) == x:
                if d.group(2) not in ROWS[1:] or d.group(2) in dest:
                    fail(f'block {n}: an unexpected dot product (row {d.group(2)})')
                dest[d.group(2)] = d.group(1)
                dps.append(i)
        if set(dest) != set(ROWS[1:]):
            fail(f'block {n}: the dot products with rows v60, v61, v59 are not all there')
        perms = [i for i in span if PERM.fullmatch(lines[i] + '\n')]
        merges = [i for i in span if MERGE.fullmatch(lines[i] + '\n')]
        if len(perms) != 2 or len(merges) != 1 or not (max(dps) < perms[0] < perms[1] < merges[0]):
            fail(f'block {n}: not three products, two permutes and a merge in that order')
        p1 = PERM.fullmatch(lines[perms[0]] + '\n').groups()
        p2 = PERM.fullmatch(lines[perms[1]] + '\n').groups()
        mg = MERGE.fullmatch(lines[merges[0]] + '\n').groups()
        if p1[1:] != (dest['v60'], 'v58', 'v6') or p2[1:] != (dest['v59'], dest['v61'], 'v7'):
            fail(f'block {n}: the permutes are not perm(v60 product, v58, v6) and perm(v59 product, v61 product, v7)')
        if mg[1:] != (p1[0], p2[0]):
            fail(f'block {n}: the merge is not unpackhi(first permute, second permute)')
        result = mg[0]
        # Nothing between the first product and the merge writes the input, v58 or a product (but its own line).
        for i in range(i0 + 1, merges[0]):
            if i in dps or i in perms:
                continue
            for r in (x, 'v58') + tuple(dest.values()) + (p1[0], p2[0]):
                if mentions(lines[i], r) and not reads_only(lines[i], r):
                    fail(f'block {n}: line {i + 1} writes l_{r} inside the block')
        for i, r in [(i, DP.fullmatch(lines[i] + '\n').group(1)) for i in dps] + [(perms[0], p1[0]), (perms[1], p2[0])]:
            removed_defs.append((n, i, r))
        removed |= set(dps) | set(perms) | {merges[0]}
        load = lambda r: f'simde_mm_load_ps(l_{r}.f32)'
        edits[i0] = ('\tif (mp3_rv) { const simde__m128 mp3_x = ' + load(x) + '; mp3_d = ::mpayne3::audio::ReverbDots('
                     + ', '.join(load(r) for r in ('v63', 'v61', 'v60', 'v59')) + ', mp3_x); simde_mm_store_ps('
                     'l_v58.f32, simde_mm_shuffle_ps(mp3_d, mp3_d, 0x00)); if (mp3_rv > 1) '
                     '[[unlikely]] ::mpayne3::audio::ReverbDotsVerify(' + ', '.join(load(r) for r in ('v63', 'v61', 'v60',
                                                                                                     'v59'))
                     + ', mp3_x, simde_mm_load_si128((simde__m128i*)l_v6.u8), simde_mm_load_si128((simde__m128i*)l_v7.u8), '
                     'mp3_d, rex::ppc::simde_mm_perm_epi8_); } else ' + lines[i0][1:] + '  ' + MARK)
        for i in dps + perms:
            edits[i] = '\tif (!mp3_rv) ' + lines[i][1:] + '  ' + MARK
        edits[merges[0]] = ('\tif (mp3_rv) simde_mm_store_ps(l_' + result + '.f32, mp3_d); else ' + lines[merges[0]][1:]
                            + '  ' + MARK)
    # The registers left unwritten: each write the change skips may reach (along any path of the function, the outer
    # loops' jumps back included) only lines the change also skips, so no other line can see that it is missing; that
    # also holds when a pass with the change follows one without it (or the other way round).
    succ = flow(lines, f0, f1)
    for n, w, r in removed_defs:
        for alias in (False, True):
            seen = sorted(reached_reads(succ, lines, w, r, alias) - removed)
            if seen:
                fail(f'block {n}: line {w + 1} writes l_{r}, which line {seen[0] + 1} may read'
                     + (' (loop locals off)' if alias else ''))
    edits[spec_line] = INCLUDE
    edits[d0 + 1] = FIRST_LOCAL + DECLS
    edits[barrier[0]] = '\tREX_LOOP_BARRIER_W();' + PREPARE
    out = list(raw)
    for i, line in edits.items():
        if lines[i] != raw[i]:  # a changed line keeps its whole text after "else": it must have no "// was:" comment
            fail(f'line {i + 1}, which the patch changes, has a "// was:" comment')
        out[i] = line
    return '\n'.join(out), len(edits)


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    path = os.path.join(gen, 'hot', NAME)
    if not os.path.isfile(path):
        print(f'mp3_patch_reverb: no app/generated/hot/{NAME} (sub_82C28858 has no bulk copy): nothing to patch; the '
              'reverb runs its original products')
        return 0
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    if MARK in text:
        print(f'mp3_patch_reverb: {NAME} already patched ({text.count(MARK)} MP3-PATCH lines)')
        return 0
    if '--check' in sys.argv:
        print(f'mp3_patch_reverb: {NAME} is NOT patched')
        return 1
    out, n = patch(text)
    if out.count('\n') != text.count('\n'):
        fail('the patch would change the line count')
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(out)
    print(f'mp3_patch_reverb: {NAME} patched (the reverb\'s matrix products at once, {n} lines)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
