#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): function starts code generation merged into the function before them, found through the
data that points at them.

Max Payne 3's first PC run stopped in _cinit: "Call to invalid or unregistered function at guest address 0x83081DE8",
a static initializer of 8 words right after its neighbour's tail `b`, so codegen ran it into that neighbour. This lists
every aligned data word (outside the code range) that points into code at an address that is not a registered function
and follows an unconditional `b`, a `blr` or a `bctr`: the C++ initializer table's entries, vtables' `this`-adjusting
thunks and member functions, and also some that are not functions (the SEH scope tables' __except jump targets,
.pdata's restgpr entry points, case labels or coincidences in data). Read each before adding it to
app/config/renut_funcs.toml (docs/MPayne3-notes.md has this game's verdicts). built_ptr_scan.py does the same for
addresses built in code (lis / addi pairs).

  python -P tools/data_code_ptrs.py [--image out/renut_image.bin] [--funcs app/generated/renut_funcs.h]
      [--code 821E0000-830CDAF4]
"""
import argparse
import bisect
import collections
import os
import re
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = 0x82000000


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', default=os.path.join(ROOT, 'out', 'renut_image.bin'))
    ap.add_argument('--funcs', default=os.path.join(ROOT, 'app', 'generated', 'renut_funcs.h'))
    ap.add_argument('--code', default='821E0000-830CDAF4', help='the code range (the log\'s "Function table" line)')
    args = ap.parse_args()
    img = open(args.image, 'rb').read()
    funcs = sorted(int(m, 16) for m in re.findall(r'DECLARE_REX_FUNC\(sub_([0-9A-F]{8})\)', open(args.funcs).read()))
    fset = set(funcs)
    lo, hi = (int(x, 16) for x in args.code.split('-'))

    def word(a):
        return struct.unpack_from('>I', img, a - BASE)[0]

    def ends_flow(w):
        return ((w >> 26) == 18 and (w & 3) == 0) or w in (0x4E800020, 0x4E800420)  # b, blr, bctr

    hits = collections.defaultdict(list)
    inside = 0
    for a in list(range(BASE, lo, 4)) + list(range((hi + 3) & ~3, BASE + len(img) - 3, 4)):
        v = word(a)
        if v < lo or v >= hi or v & 3 or v in fset:
            continue
        inside += 1
        if ends_flow(word(v - 4)):
            hits[v].append(a)
    print(f'{inside} data words point inside functions; {len(hits)} distinct targets right after b / blr / bctr')
    for v in sorted(hits):
        i = bisect.bisect_right(funcs, v) - 1
        refs = ', '.join(f'0x{r:08X}' for r in hits[v][:4])
        print(f'  0x{v:08X} inside sub_{funcs[i]:08X}  first ins 0x{word(v):08X}  from {len(hits[v])}: {refs}')


if __name__ == '__main__':
    main()
