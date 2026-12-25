#!/usr/bin/env python3
"""MPayne3-nx (2026-12-12): a vector stored to the guest stack and read straight back as a 32-bit word, from the register.

The Xenon's VMX has no move from a vector register to a float or integer register: the game's vector code writes a
result to its stack with stvx and reads one word of it back with lfs / lwz (the culling loop of sub_82937DE0, the main
thread's busiest function in the fights, does it for every corner of a box against every plane: a dot product, stvx,
lfs, a compare). In a machine copy (tools/localize_native.py) the pair is

    RT.s64 = R1.s64 + OFF;                                   (RT: the slot's address, OFF a multiple of 16)
    ea = (RT.u32) & ~0xF;
    if (s.Note((u32)(ea), 16)) simde_mm_store_si128((simde__m128i*)REX_RAW_ADDR(ea), REX_BSWAP128(simde_mm_load_si128((simde__m128i*)VR.u8)));
    if (s.Stopped()) return;                                 (in some copies)
    FB.u32 = REX_LOAD_D_U32(R1.u32, OFF + 4k);               (k = 0..3; FB any local or register's u32)

The store writes the 16 bytes of VR byte-reversed (REX_BSWAP128), so the big-endian word at OFF + 4k is VR's host lane
3 - k. This rewrites the load as

    FB.u32 = (std::is_same_v<S, ::banjo::hot::Fast> && (RT.u32 & 0xF) == 0) ? VR.u32[3 - k] : REX_LOAD_D_U32(R1.u32, OFF + 4k);

Exact: when the slot is 16-byte aligned (ea == RT) the word just stored is VR's lane, bit for bit, and nothing stands
between the store and the load but the guard's Stopped() test (no label, no other statement); the guest stack is the
thread's own. Otherwise (an unaligned RT, or the guard's logged form, where Note() may skip the store) the original load
runs; so does the measuring form (Counting). The store itself stays (the slot may be read again later), so memory is unchanged; only the load and its wait on
the store go. Only the copies' running forms (`template <class S> static void f_sub_...`) are touched; the logged
originals (o_sub_...) are not.

Run last by tools/post_codegen.py (after the copies are written). Idempotent: a rewritten load is not matched again.
MPAYNE3_VEC_RELOAD=0: nothing is rewritten.

  python tools/mp3_vec_reload.py [--gen <generated folder>] [--check]

--check: count the pairs and the rewritten ones, write nothing.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '/*MP3-VR*/'

REG = r'(?:ctx\.|ll_|l_)?r\d+'
ADDR = re.compile(r'^\t(' + REG + r')\.s64 = (' + REG + r')\.s64 \+ (\d+);$')
EA = re.compile(r'^\tea = \((' + REG + r')\.u32\) & ~0xF;$')
STORE = re.compile(r'^\t(?:if \(s\.Note\(\(u32\)\(ea\), 16\)\) )?simde_mm_store_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(ea\), '
                   r'REX_BSWAP128\(simde_mm_load_si128\(\(simde__m128i\*\)(\w+(?:\.\w+)?)\.u8\)\)\);$')
LOAD = re.compile(r'^\t(\w+(?:\.\w+)?)\.u32 = REX_LOAD_D_U32\((' + REG + r')\.u32, (\d+)\);$')
FUNC = re.compile(r'^static void f_sub_[0-9A-F]{8}\(')
WRITES = r'\b{0}\.(?:s64|u64|s32|u32|s16|u16|s8|u8)\s*(?:=|\+=|-=|&=|\|=|\^=|<<=|>>=)(?!=)'
# Statements that may stand between the store and the load: none writes guest memory, calls, or is a label (a branch
# out is fine: the load is reached only by falling through, after the store). Each is checked further below: it must
# not write RT, R1 or VR.
ALLOW = [
    re.compile(r'^\ts\.Hit\(\d+\);$'),
    re.compile(r'^\tif \(s\.Stopped\(\)\) return;$'),
    re.compile(r'^\tif \(!?cr\d\.(?:lt|gt|eq|so)\) goto loc_[0-9A-F]+;$'),
    re.compile(r'^\tREX_COMPARE_\w+\(cr\d, [^;]*\);$'),
    re.compile(r'^\tctx\.fpscr\.(?:enable|disable)FlushMode\(\);$'),
]
ASSIGN = re.compile(r'^\t((?:ctx\.|ll_|l_)?(?:r|f|fb)\d+)\.(?:s64|u64|s32|u32|f64) = ([^;]*);(?: /\*MP3-VR\*/)?$')
VWRITE = re.compile(r'^\tsimde_mm_store_(?:si128|ps)\((?:\(simde__m128i\*\))?((?:ctx\.|ll_|l_)?v\d+)\.(?:u8|f32), (.*)\);$')
BAD = ('STORE', 'sub_', '__imp__', 'memcpy', 'memset', 'DCBZ', 'Open', 'ctx.fn', 'Note(', 'MMIO')


def between_ok(t):
    """(kind, written name) of a statement that may stand between the store and the load, or None."""
    if any(a.match(t) for a in ALLOW):
        return ('none', None)
    m = ASSIGN.match(t)
    if m and not any(b in m.group(2) for b in BAD):
        return ('reg', m.group(1))
    m = VWRITE.match(t)
    if m and not any(b in m.group(2) for b in BAD):
        return ('vec', m.group(1))
    return None


def rewrite(text):
    lines = text.split('\n')
    out, n_pairs, n_new = [], 0, 0
    in_fast = False
    for i, l in enumerate(lines):
        if l.startswith('static void '):
            in_fast = bool(FUNC.match(l)) and i > 0 and lines[i - 1].startswith('template <class S>')
        if in_fast and l.endswith(');') and 'REX_LOAD_D_U32(' in l and MARK not in l:
            m = LOAD.match(l)
            st = None
            written = []
            j = i - 1
            while m and j >= 1 and j > i - 14:
                st = STORE.match(lines[j])
                if st:
                    break
                w = between_ok(lines[j])
                if w is None:
                    break
                written.append(w)
                j -= 1
            ea = EA.match(lines[j - 1]) if st else None
            if ea:
                rt, vr = ea.group(1), st.group(1)
                # RT's address: within the twelve statements before the ea line, no label and no other write of RT
                # (or of R1) between it and the ea line.
                for a in range(j - 2, max(j - 14, -1), -1):
                    t = lines[a]
                    if t.startswith('loc_') or t.startswith('}') or t.startswith('{'):
                        break
                    am = ADDR.match(t)
                    if am and am.group(1) == rt:
                        r1, off = am.group(2), int(am.group(3))
                        before = lines[a + 1:j - 1]
                        clean = not any(re.search(WRITES.format(re.escape(x)), b) for b in before for x in (rt, r1))
                        # Between the store and the load: RT, R1 and VR unchanged (the field of the written name).
                        clean = clean and not any((k == 'reg' and n in (rt, r1)) or (k == 'vec' and n == vr)
                                                  for k, n in written)
                        off2 = int(m.group(3))
                        if clean and m.group(2) == r1 and off % 16 == 0 and off <= off2 < off + 16 and off2 % 4 == 0:
                            n_pairs += 1
                            k = (off2 - off) // 4
                            fb = m.group(1)
                            l = ('\t%s.u32 = (std::is_same_v<S, ::banjo::hot::Fast> && (%s.u32 & 0xF) == 0) ? %s.u32[%d] : '
                                 'REX_LOAD_D_U32(%s.u32, %d); %s' % (fb, rt, vr, 3 - k, r1, off2, MARK))
                            n_new += 1
                        break
                    if re.search(WRITES.format(re.escape(rt)), t):
                        break
        out.append(l)
    return '\n'.join(out), n_pairs, n_new


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    if os.environ.get('MPAYNE3_VEC_RELOAD', '1') == '0':
        print('mp3_vec_reload: off (MPAYNE3_VEC_RELOAD=0): nothing rewritten')
        return 0
    check = '--check' in sys.argv
    files = sorted(glob.glob(os.path.join(gen, 'hot', 'n_*.h')))
    total, done, changed, already = 0, 0, 0, 0
    for p in files:
        with open(p, encoding='utf-8', newline='') as f:
            text = f.read()
        already += text.count(MARK)
        if 'REX_BSWAP128' not in text:
            continue
        new, pairs, n = rewrite(text)
        total += pairs
        if n and not check:
            with open(p, 'w', encoding='utf-8', newline='') as f:
                f.write(new)
            changed += 1
            done += n
    verb = 'would rewrite' if check else 'rewrote'
    print(f'mp3_vec_reload: {verb} {total} stack reloads of a just-stored vector as its lane ({changed} copies '
          f'written; {already} already rewritten)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
