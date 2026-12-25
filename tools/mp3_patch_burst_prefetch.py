#!/usr/bin/env python3
"""MPayne3-nx (2026-12-16): the game's prefetch bursts go to the L2 cache (a hint: no result changes).

The game prefetches the next object of a list whole: a loop of 5 to 10 `dcbt`, 128 bytes apart, 10 to 20 lines of the
Switch's CPU. The A57 keeps six cache line requests of a core in flight: the burst's later `prfm pldl1keep` waits until
an earlier line is there, with nothing left to do meanwhile (out/console_runs/R37: 0.5 % of all running samples on these
instructions, 0.4 % of a core in sub_82BEE718 and 0.35 % in sub_82BCFDD8 alone). A prefetch to L2 does not hold an L1
line buffer.

Changes the one line of each such loop in the machine copies (app/generated/hot/n_*.h, the fast and the original form).
Only loops whose count is a constant from 5 to 10: the long ones (memset, memcpy) and the pairs stay as they are. No line
and no branch is added. Idempotent. tools/post_codegen.py runs it.

  python tools/mp3_patch_burst_prefetch.py [--gen <generated folder>] [--check | --restore]
"""
import argparse
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '  // MP3-BURST-L2 (tools/mp3_patch_burst_prefetch.py)'
LOOP = re.compile(r'(\nloc_(\w+):\n(?:\ts\.Hit\(\d+\);\n)?)\tREX_PREFETCH\(([^;\n]*), 0\);\n'
                  r'(\t[^\n]* \+ 128;\n\t--ctr\.u64;\n\tif \(ctr\.u32 != 0\) goto loc_\2;)')
# REX_PREFETCH's two lines (a guest line is 128 bytes: app/generated/renut_pch.h), with locality 2: pldl2keep.
L2 = ('{ const char* mp3_line = (const char*)REX_RAW_ADDR((u32)(%s) & ~127u); __builtin_prefetch(mp3_line, 0, 2); '
      '__builtin_prefetch(mp3_line + 64, 0, 2); }')
BACK = re.compile(r'\t' + re.escape(L2).replace('%s', r'([^;\n]*)') + re.escape(MARK) + '\n')


def count_of(text, at):
    """The loop's count when it is a constant set just in front of it, else None."""
    head = text[max(0, at - 1500):at]
    m = list(re.finditer(r'ctr\.u64 = (\w+(?:\.\w+)?)\.u64;', head))
    if not m:
        return None
    reg = re.escape(m[-1].group(1))
    c = list(re.finditer(r'\t%s\.s64 = (-?[\w.+ ]+);' % reg, head[:m[-1].start()]))
    if not c or not re.fullmatch(r'\d+', c[-1].group(1)):
        return None
    return int(c[-1].group(1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', default=os.path.join(ROOT, 'app', 'generated'))
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--check', action='store_true', help='exit 1 when a burst is not patched (writes nothing)')
    a = ap.parse_args()
    total, files, left = 0, 0, 0
    for path in sorted(glob.glob(os.path.join(a.gen, 'hot', 'n_*.h'))):
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if a.restore:
            new, n = BACK.subn(lambda m: f'\tREX_PREFETCH({m.group(1)}, 0);\n', text)
        else:
            n = 0
            out, last = [], 0
            for m in LOOP.finditer(text):
                c = count_of(text, m.start())
                if c is None or not 5 <= c <= 10:
                    continue
                out.append(text[last:m.start()])
                out.append(f'{m.group(1)}\t{L2 % m.group(3)}{MARK}\n{m.group(4)}')
                last = m.end()
                n += 1
            new = ''.join(out) + text[last:]
        if not n:
            continue
        total, files = total + n, files + 1
        if a.check:
            left += n
            continue
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(new)
        print(f'mp3_patch_burst_prefetch: {os.path.basename(path)}: {n} {"restored" if a.restore else "to L2"}')
    if a.check:
        print(f'mp3_patch_burst_prefetch: {left} bursts not patched')
        sys.exit(1 if left else 0)
    print(f'mp3_patch_burst_prefetch: {total} bursts in {files} copies')


if __name__ == '__main__':
    main()
