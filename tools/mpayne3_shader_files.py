#!/usr/bin/env python3
"""MPayne3-nx (2026-12-05): where the web installer finds Max Payne 3's shaders in the player's game files.

Of the port's 3,829 shaders (out/renut_shader_dump, every container the PC build translated), 34 are containers stored
in default.xex (23 of them at offsets that are not a multiple of 4, which an aligned scan misses) and 3,795 are in the
231 effect files (.fxc) of common.rpf, disc 1's RAGE archive (RPF4). Each .fxc is a raw deflate stream inside the
archive. The archive's table of contents is encrypted (AES-256, ECB, each 16-byte block decrypted 16 times, as in
other RAGE games of that age) with a key the game's own executable holds; this tool finds that key in the player's
decrypted image (out/renut_image.bin) by its SHA-256 below, so the key itself is written nowhere. The table gives each
.fxc's offset (in 8-byte units), its size and its stored size (bit 30: compressed).

It writes few records (file, offset, sizes, coding) that hold the 3,795, chosen greedily (the most still-missing
shaders per stored byte), and where each container is inside its decoded record, plus the SHA-256 of the 34 in
default.xex. Numbers and hashes only, no game data: they go into the installer's release/manifest.json
(tools/make_release.py --records). The page reads each record with its "deflate" coding (raw deflate:
DecompressionStream('deflate-raw')), so it needs no key either.

  python tools/mpayne3_shader_files.py --image out/renut_image.bin --game <disc 1 folder> \
      --wanted out/renut_shader_dump --out out/mpayne3_shader_files.json
"""
import argparse
import hashlib
import json
import os
import re
import struct
import sys
import zlib

# The SHA-256 of the 32-byte key of common.rpf's table, and where it was in the image of the disc's default.xex (out/
# renut_image.bin, 2026-12-05). Another image is searched at every offset (about a minute).
KEY_SHA256 = '58cabcb6c28798aa15277e36caccf1afc9b9e46eff3e54ae644a586f66b80640'
KEY_AT = 0x1178B00
ARCHIVE = 'common.rpf'


# --- AES-256 decryption (FIPS-197), table form; slow in Python but enough for one table of contents ----------------
def _tables():
    sbox = [0] * 256
    p = q = 1
    while True:  # p runs over GF(2^8)* by 3, q over the inverses by 3^-1
        p = p ^ ((p << 1) & 0xFF) ^ (0x1B if p & 0x80 else 0)
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        x = q ^ ((q << 1) | (q >> 7)) & 0xFF ^ ((q << 2) | (q >> 6)) & 0xFF ^ ((q << 3) | (q >> 5)) & 0xFF \
            ^ ((q << 4) | (q >> 4)) & 0xFF
        sbox[p] = (x ^ 0x63) & 0xFF
        if p == 1:
            break
    sbox[0] = 0x63
    inv = [0] * 256
    for i, v in enumerate(sbox):
        inv[v] = i

    def mul(a, b):
        r = 0
        while b:
            if b & 1:
                r ^= a
            a = ((a << 1) ^ 0x1B) & 0xFF if a & 0x80 else a << 1
            b >>= 1
        return r

    td0 = [(mul(inv[x], 14) << 24) | (mul(inv[x], 9) << 16) | (mul(inv[x], 13) << 8) | mul(inv[x], 11)
           for x in range(256)]
    ror = lambda v, n: ((v >> n) | (v << (32 - n))) & 0xFFFFFFFF  # noqa: E731
    return sbox, inv, td0, [ror(v, 8) for v in td0], [ror(v, 16) for v in td0], [ror(v, 24) for v in td0]


SBOX, INV_SBOX, TD0, TD1, TD2, TD3 = _tables()


def aes256_decrypt_keys(key):
    nk, nr = 8, 14
    w = list(struct.unpack('>8I', key))
    rcon = 1
    for i in range(nk, 4 * (nr + 1)):
        t = w[i - 1]
        if i % nk == 0:
            t = ((t << 8) | (t >> 24)) & 0xFFFFFFFF
            t = (SBOX[t >> 24] << 24) | (SBOX[(t >> 16) & 0xFF] << 16) | (SBOX[(t >> 8) & 0xFF] << 8) | SBOX[t & 0xFF]
            t ^= rcon << 24
            rcon = ((rcon << 1) ^ 0x11B) if rcon & 0x80 else rcon << 1
        elif i % nk == 4:
            t = (SBOX[t >> 24] << 24) | (SBOX[(t >> 16) & 0xFF] << 16) | (SBOX[(t >> 8) & 0xFF] << 8) | SBOX[t & 0xFF]
        w.append(w[i - nk] ^ t)
    rk = []
    for r in range(nr, -1, -1):  # the round keys in reverse order, InvMixColumns on the inner ones
        for j in range(4):
            v = w[4 * r + j]
            if 0 < r < nr:
                v = TD0[SBOX[v >> 24]] ^ TD1[SBOX[(v >> 16) & 0xFF]] ^ TD2[SBOX[(v >> 8) & 0xFF]] ^ TD3[SBOX[v & 0xFF]]
            rk.append(v)
    return rk


def aes256_decrypt_block(rk, s0, s1, s2, s3):
    s0 ^= rk[0]
    s1 ^= rk[1]
    s2 ^= rk[2]
    s3 ^= rk[3]
    for r in range(1, 14):
        k = 4 * r
        t0 = TD0[s0 >> 24] ^ TD1[(s3 >> 16) & 0xFF] ^ TD2[(s2 >> 8) & 0xFF] ^ TD3[s1 & 0xFF] ^ rk[k]
        t1 = TD0[s1 >> 24] ^ TD1[(s0 >> 16) & 0xFF] ^ TD2[(s3 >> 8) & 0xFF] ^ TD3[s2 & 0xFF] ^ rk[k + 1]
        t2 = TD0[s2 >> 24] ^ TD1[(s1 >> 16) & 0xFF] ^ TD2[(s0 >> 8) & 0xFF] ^ TD3[s3 & 0xFF] ^ rk[k + 2]
        t3 = TD0[s3 >> 24] ^ TD1[(s2 >> 16) & 0xFF] ^ TD2[(s1 >> 8) & 0xFF] ^ TD3[s0 & 0xFF] ^ rk[k + 3]
        s0, s1, s2, s3 = t0, t1, t2, t3
    i = INV_SBOX
    return ((i[s0 >> 24] << 24 | i[(s3 >> 16) & 0xFF] << 16 | i[(s2 >> 8) & 0xFF] << 8 | i[s1 & 0xFF]) ^ rk[56],
            (i[s1 >> 24] << 24 | i[(s0 >> 16) & 0xFF] << 16 | i[(s3 >> 8) & 0xFF] << 8 | i[s2 & 0xFF]) ^ rk[57],
            (i[s2 >> 24] << 24 | i[(s1 >> 16) & 0xFF] << 16 | i[(s0 >> 8) & 0xFF] << 8 | i[s3 & 0xFF]) ^ rk[58],
            (i[s3 >> 24] << 24 | i[(s2 >> 16) & 0xFF] << 16 | i[(s1 >> 8) & 0xFF] << 8 | i[s0 & 0xFF]) ^ rk[59])


def decrypt_toc(key, data, rounds=16):
    rk = aes256_decrypt_keys(key)
    out = bytearray(len(data))
    for o in range(0, len(data) - 15, 16):
        s = struct.unpack_from('>4I', data, o)
        for _ in range(rounds):
            s = aes256_decrypt_block(rk, *s)
        struct.pack_into('>4I', out, o, *s)
    return bytes(out)


# --- the archive -----------------------------------------------------------------------------------------------------
def find_key(image):
    if hashlib.sha256(image[KEY_AT:KEY_AT + 32]).hexdigest() == KEY_SHA256:
        return image[KEY_AT:KEY_AT + 32]
    for o in range(len(image) - 31):
        if hashlib.sha256(image[o:o + 32]).digest().hex() == KEY_SHA256:
            return image[o:o + 32]
    sys.exit('mpayne3_shader_files: the archive key is not in this image (another edition of the game?)')


def rpf4_files(path, key):
    """[(path in the archive, size, offset in bytes, stored size, compressed)] of an RPF4 archive."""
    with open(path, 'rb') as f:
        head = f.read(20)
        if head[:4] != b'RPF4':
            sys.exit(f'mpayne3_shader_files: {path} is not an RPF4 archive')
        toc_size, count, _unknown, encrypted = struct.unpack_from('<IIII', head, 4)
        f.seek(0x800)
        toc = f.read(toc_size)
    if encrypted:
        toc = decrypt_toc(key, toc)
    names_at = count * 16

    def ent(i):
        return struct.unpack_from('<IIII', toc, i * 16)

    def name(at):
        return toc[names_at + at:toc.index(b'\0', names_at + at)].decode('latin1')

    root = ent(0)
    if root[0] != 0 or not root[2] & 0x80000000:
        sys.exit(f'mpayne3_shader_files: {path}: the table of contents did not decrypt to a root folder')
    out = []

    def walk(i, where):
        e = ent(i)
        if e[2] & 0x80000000:
            first = e[2] & 0x7FFFFFFF
            for c in range(first, first + e[3]):
                walk(c, where.rstrip('/') + '/' + name(ent(c)[0]))
        elif not e[3] & 0x80000000:  # a resource has bit 31 (none of the .fxc)
            out.append((where, e[1], e[2] * 8, e[3] & 0x3FFFFFFF, bool(e[3] & 0x40000000)))

    walk(0, '/')
    return out


def containers(data):
    """(offset, bytes) of every shader container in data, at any offset (the port's renut_shader_dump.py test,
    without its alignment)."""
    for m in re.finditer(rb'\x10\x2a\x11', data):
        o = m.start()
        if o + 0x24 > len(data):
            continue
        virt, phys = struct.unpack_from('>II', data, o + 4)
        ct, dt, so = struct.unpack_from('>III', data, o + 0x10)
        if not (0x24 <= virt < 0x10000 and 0 < phys < 0x100000 and o + virt <= len(data)):
            continue
        if ct >= virt or dt >= virt or not (0x24 <= so < virt - 8):
            continue
        poff, psize = struct.unpack_from('>II', data, o + so)
        if poff + psize != phys:
            continue
        yield o, data[o:o + virt + phys]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', required=True, help='the decrypted image of default.xex (out/renut_image.bin)')
    ap.add_argument('--game', required=True, help='disc 1\'s folder (with default.xex and common.rpf)')
    ap.add_argument('--wanted', required=True, help='the folder of every shader of the build (out/renut_shader_dump)')
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    wanted = {}
    for n in os.listdir(a.wanted):
        if re.fullmatch(r'(vs|ps)_[0-9a-f]{16}\.bin', n):
            wanted[open(os.path.join(a.wanted, n), 'rb').read()] = n[:-4]
    image = open(a.image, 'rb').read()
    in_image = {}
    for _o, blob in containers(image):
        if blob in wanted:
            in_image[wanted[blob]] = hashlib.sha256(blob).hexdigest()
    key = find_key(image)
    archive = os.path.join(a.game, ARCHIVE)
    stored_data = open(archive, 'rb').read()
    candidates = []
    for where, size, offset, stored, compressed in rpf4_files(archive, key):
        if not where.lower().endswith('.fxc'):
            continue
        raw = stored_data[offset:offset + stored]
        data = zlib.decompress(raw, -15) if compressed else raw
        if len(data) != size:
            sys.exit(f'mpayne3_shader_files: {where}: {len(data)} bytes decoded, the table says {size}')
        held = {}
        for at, blob in containers(data):
            n = wanted.get(blob)
            if n and n not in in_image and n not in held:
                held[n] = (at, len(blob), hashlib.sha256(blob).hexdigest())
        if held:
            candidates.append({'where': where, 'offset': offset, 'stored': stored, 'size': size,
                               'codec': 'deflate' if compressed else 'raw', 'held': held})
    # Greedy: the records that hold the most still-missing shaders per stored byte, until none is missing.
    rest = set(wanted.values()) - set(in_image)
    chosen = []
    while rest:
        best = max(candidates, key=lambda c: len(rest & c['held'].keys()) / c['stored'])
        take = {n: v for n, v in best['held'].items() if n in rest}
        if not take:
            break
        rest -= take.keys()
        chosen.append({'file': ARCHIVE, 'offset': best['offset'], 'stored': best['stored'], 'size': best['size'],
                       'codec': best['codec'], 'entry': best['where'],
                       'containers': [{'at': v[0], 'length': v[1], 'sha256': v[2]}
                                      for v in sorted(take.values())]})
    if rest:
        sys.exit(f'mpayne3_shader_files: {len(rest)} shaders are neither in default.xex nor in {ARCHIVE}\'s effect '
                 f'files (the NRO must carry those itself): {", ".join(sorted(rest)[:8])}')
    out = {'image_sha256': sorted(set(in_image.values())), 'files': sorted(chosen, key=lambda r: r['offset'])}
    with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(out, f, indent=1)
    held = sum(len(r['containers']) for r in chosen)
    print(f'{len(wanted)} shaders: {len(in_image)} in default.xex, {held} in {len(chosen)} records of {ARCHIVE} '
          f'({sum(r["stored"] for r in chosen) / 1e6:.2f} MB to read)')


if __name__ == '__main__':
    main()
