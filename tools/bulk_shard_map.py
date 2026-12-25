#!/usr/bin/env python3
"""MPayne3-nx (2026-12-05): the bulk copies' shard layout a PGO profile was trained with, read back from the profile.

tools/localize_native.py packs the bulk copies (app/src/cpu/hot/localized_bulk.txt) into the shards
banjo_hot_bulk_<k>.inc (compiled by app/src/cpu/banjo_hot_shard_<k>.cpp). It used to pack them by header size alone,
largest first into the lightest shard, so a header that changed size could move most copies to another shard. A copy
compiled in another shard than at the instrumented build has no profile there: GCC reads one .gcda per object, the
copy's own (static) function is identified with the object's name in its profile id, and the public function the
in-place form defines (REX_HOOK_RAW(sub_X), from the BANJO_HOT_HOOK_BULK line) has a line checksum of its line in the
.inc. After the sub_82953018 prefetch rule (NRO 1a4445b9) 811 of the 1,296 copies sat in another shard than in round
4's profile (docs/MPayne3-notes.md, "The bulk copies' shards and the profile").

This reads, for every shard's .gcda of the profile folder, the records of the public functions sub_<X>: the profile
id (the CRC of the name: which shard) and the line checksum (the CRC of the line, the .inc's path as the compiler saw
it and the name: which line). It writes the layout as `<copy> <shard> <line>` lines, which write_list then keeps:
a copy in the map goes to its shard and line, a new one to the end of the lightest shard.

  python tools/bulk_shard_map.py [--profile pgo-inplace] [--out pgo-inplace/bulk_shards.txt] [--check]
  --check: write nothing; say how many of the current .inc files' copies sit where the profile has them.
"""
import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOT = os.path.join(ROOT, 'app', 'generated', 'hot')
def _dump_tool():
    # DEVKITPRO is an MSYS path (/opt/devkitpro) in devkitPro's own shell: the Windows folder is tried too.
    cands = [os.environ.get('GCOV_DUMP', '')]
    for base in (os.environ.get('DEVKITPRO', ''), r'C:\devkitPro'):
        if base:
            cands.append(os.path.join(base, 'devkitA64', 'bin', 'aarch64-none-elf-gcov-dump.exe'))
    return next((c for c in cands if c and os.path.isfile(c)), cands[-1])


DUMP = _dump_tool()

_TABLE = []
for _i in range(256):
    _c = _i << 24
    for _ in range(8):
        _c = ((_c << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if _c & 0x80000000 else (_c << 1) & 0xFFFFFFFF
    _TABLE.append(_c)


def crc_bytes(chksum, data):
    for b in data:
        chksum = ((chksum << 8) & 0xFFFFFFFF) ^ _TABLE[((chksum >> 24) ^ b) & 0xFF]
    return chksum


def crc_string(chksum, s):
    """GCC's coverage_checksum_string through crc32_string: the string and its terminating NUL, MSB first."""
    return crc_bytes(chksum, s.encode('utf-8') + b'\0')


def profile_id(name):
    c = crc_string(0, name) & 0x7FFFFFFF
    return c or 1


def shard_count():
    return len([f for f in os.listdir(os.path.join(ROOT, 'app', 'src', 'cpu'))
                if re.fullmatch(r'banjo_hot_shard_\d+\.cpp', f)])


def inc_path(k):
    """The shard's .inc as the compiler names it (its include folder's absolute path, forward slashes)."""
    return os.path.join(HOT, f'banjo_hot_bulk_{k}.inc').replace('\\', '/')


def records(profile, k):
    path = os.path.join(profile, f'CMakeFiles#renut.dir#src#cpu#banjo_hot_shard_{k}.cpp.gcda')
    if not os.path.isfile(path):
        return {}
    out = subprocess.run([DUMP, '-l', path], capture_output=True, text=True).stdout
    return {int(a): int(b, 16) for a, b in re.findall(r'FUNCTION ident=(\d+), lineno_checksum=0x([0-9a-f]+)', out)}


def current_layout(shards):
    """{copy: (shard, line)} of the BANJO_HOT_HOOK_BULK lines of the current .inc files."""
    out = {}
    for k in range(shards):
        path = os.path.join(HOT, f'banjo_hot_bulk_{k}.inc')
        if not os.path.isfile(path):
            continue
        for n, line in enumerate(open(path, encoding='utf-8'), 1):
            m = re.match(r'BANJO_HOT_HOOK_BULK\((\w+),', line)
            if m:
                out[m.group(1)] = (k, n)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--profile', default=os.path.join(ROOT, 'pgo-inplace'))
    ap.add_argument('--out', default=None)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--max-line', type=int, default=4000)
    a = ap.parse_args()
    shards = shard_count()
    cur = current_layout(shards)
    if not cur:
        sys.exit('bulk_shard_map: no app/generated/hot/banjo_hot_bulk_<k>.inc (run tools/post_codegen.py first)')
    by_id = {profile_id(sym): sym for sym in cur}
    found = {}
    for k in range(shards):
        rec = records(a.profile, k)
        path = inc_path(k)
        # coverage_compute_lineno_checksum: the line is the CRC's starting value, then the file, then the name.
        pre = [crc_string(line, path) for line in range(a.max_line + 1)]
        for ident, checksum in rec.items():
            sym = by_id.get(ident)
            if sym is None:
                continue
            for line in range(1, a.max_line + 1):
                if crc_string(pre[line], sym) == checksum:
                    found[sym] = (k, line)
                    break
            else:
                found[sym] = (k, 0)  # its shard, its line not found
    same = sum(1 for s, kl in cur.items() if found.get(s) == kl)
    same_shard = sum(1 for s, kl in cur.items() if s in found and found[s][0] == kl[0])
    print(f'bulk_shard_map: {len(cur)} copies in the .inc files; the profile ({os.path.basename(a.profile)}) has '
          f'{len(found)} of them ({sum(1 for v in found.values() if v[1] == 0)} without their line); '
          f'{same_shard} in their profile\'s shard now, {same} on their profile\'s line too')
    if a.check:
        return
    out = a.out or os.path.join(a.profile, 'bulk_shards.txt')
    lines = ['# GENERATED by tools/bulk_shard_map.py from this folder\'s .gcda files (MPayne3-nx, 2026-12-05): the shard',
             '# and the .inc line of each bulk copy\'s BANJO_HOT_HOOK_BULK at the profile\'s instrumented build;',
             '# tools/localize_native.py keeps them (a copy compiled elsewhere has no profile). `<copy> <shard> <line>`.']
    for sym, (k, line) in sorted(found.items(), key=lambda e: (e[1][0], e[1][1], e[0])):
        lines.append(f'{sym} {k} {line}')
    open(out, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')
    print(f'bulk_shard_map: wrote {out} ({len(found)} copies)')


if __name__ == '__main__':
    main()
