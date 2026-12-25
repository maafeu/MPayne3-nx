#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): a DKSH cache index (deko3d_shaders.bin.idx) that lists only its first N records.

To repeat a console start whose index was stale (records appended after it, which LoadCache walks and then writes the
index again): run P1 of the PGO + LTO comparison started with 1,361 records listed and 79 walked, and crashed; the runs
after it started with all 1,440 listed. The format is banjo_renut_deko3d.cpp's CacheIndexHead / CacheIndexRecord: an
80-byte head ("BDKI", version 1, the cache tag, the cache's length when written, the count, the first and the last
listed records' keys, DKSH offsets and sizes) and 16-byte records (key; the DKSH offset in the low 40 bits, its size in
the high 24), sorted by offset. The kept records are the first N by offset; the head's length is the end of the last
kept one, as LoadCache wrote it when the cache ended there.

  python tools/dksh_index_truncate.py IN.idx OUT.idx N
"""
import struct
import sys

HEAD = struct.Struct('<4sI16sQQQQQQII')
REC = struct.Struct('<QQ')
AT_MASK = 0xFFFFFFFFFF


def main():
    src, dst, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
    data = open(src, 'rb').read()
    magic, version, tag, length, count, *_ = HEAD.unpack_from(data, 0)
    if magic != b'BDKI' or version != 1 or len(data) != HEAD.size + count * REC.size:
        sys.exit(f'{src}: not a version 1 DKSH cache index of its own size ({magic}, {version}, {count} records)')
    recs = sorted((REC.unpack_from(data, HEAD.size + i * REC.size) for i in range(count)), key=lambda r: r[1] & AT_MASK)
    if not 0 < n <= count:
        sys.exit(f'N must be 1-{count}')
    kept = recs[:n]
    first, last = kept[0], kept[-1]
    first_at, first_size = first[1] & AT_MASK, first[1] >> 40
    last_at, last_size = last[1] & AT_MASK, last[1] >> 40
    head = HEAD.pack(b'BDKI', 1, tag, last_at + last_size, n, first[0], last[0], first_at, last_at, first_size,
                     last_size)
    with open(dst, 'wb') as f:
        f.write(head)
        for r in kept:
            f.write(REC.pack(*r))
    print(f'{dst}: {n} of {count} records, length {last_at + last_size} (the cache index said {length}); '
          f'the {count - n} after it are walked at the next start')


if __name__ == '__main__':
    main()
