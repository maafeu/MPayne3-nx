#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): is the stencil an EDRAM depth restore left the words' low byte at every pixel?

Both images from one RenderDoc capture: WORDS, the colour target the game copied the depth words into (the draw the
restore follows, saved by tools/rdc_draw_detail.py as out_eN_ID.png: RGBA8, the low byte in R), and STENCIL, the depth
target's stencil after the restore's last pass (tools/rdc_stencil_at.py: one byte a pixel, in R). Depth pixel x takes the
words texel at x with the halves of its 80-pixel EDRAM tile column swapped (depth_restore_ps.hlsl SwapHalfTile, render
scale 1). Prints the pixels that differ (none: the restore is exact there) and the stencil values found.

  python -I tools/check_restore_stencil.py WORDS.png STENCIL.png
  python -I tools/check_restore_stencil.py --depth WORDS.png depth_grid.txt   (tools/rdc_depth_grid.py's picks: the
      depth against the words' upper 24 bits as a 20e4 float, D24FS8, clamped to 0..1 as a depth output is; and the
      stencil again)
"""
import struct
import sys
from collections import Counter

from PIL import Image


def swap_half_tile(x):
    return x + 40 if (x % 80) < 40 else x - 40


def decode_20e4(value):
    """depth_restore_ps.hlsl's DecodeFloat20e4, in float32."""
    exponent = value >> 20
    mantissa = value & 0xFFFFF
    if exponent == 0:
        f = struct.unpack('<f', struct.pack('<f', mantissa * (1.0 / 17179869184.0)))[0]
    else:
        f = struct.unpack('<f', struct.pack('<I', (((exponent + 112) << 23) | (mantissa << 3)) & 0xFFFFFFFF))[0]
    return min(max(f, 0.0), 1.0)


def check_depth(words_path, grid_path):
    words = Image.open(words_path).convert('RGBA')
    wp = words.load()
    n = differ = 0
    for line in open(grid_path):
        if line.startswith('#'):
            if 'ERROR' in line:
                print(line.strip())
            continue
        x, y, bits, stencil = line.split()
        x, y, stencil = int(x), int(y), int(stencil)
        r, g, b, a = wp[swap_half_tile(x), y]
        word = r | (g << 8) | (b << 16) | (a << 24)
        expected = struct.unpack('<I', struct.pack('<f', decode_20e4(word >> 8)))[0]
        n += 1
        if int(bits, 16) != expected or stencil != r:
            differ += 1
            if differ <= 10:
                print(f'  ({x},{y}): depth {bits} stencil {stencil:02X}; words give {expected:08x} {r:02X}')
    print(f'{n} picks: {differ} differ in depth or stencil')
    return 1 if differ or not n else 0


def main():
    if sys.argv[1] == '--depth':
        return check_depth(sys.argv[2], sys.argv[3])
    words = Image.open(sys.argv[1]).convert('RGBA')
    stencil = Image.open(sys.argv[2]).convert('RGBA')
    w = min(words.width, stencil.width)
    h = min(words.height, stencil.height)
    wp = words.load()
    sp = stencil.load()
    differ = 0
    shown = 0
    values = Counter()
    for y in range(h):
        for x in range(w):
            sx = swap_half_tile(x)
            expected = wp[sx, y][0] if sx < words.width else 0
            got = sp[x, y][0]
            values[got] += 1
            if got != expected:
                differ += 1
                if shown < 10:
                    print(f'  ({x},{y}): stencil {got:02X}, words {expected:02X}')
                    shown += 1
    print(f'{w}x{h}: {differ} pixels differ; stencil values', ' '.join(f'{v:02X}:{n}' for v, n in values.most_common(8)))
    return 1 if differ else 0


if __name__ == '__main__':
    sys.exit(main())
