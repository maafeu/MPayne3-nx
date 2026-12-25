#!/usr/bin/env python3
# MPayne3-nx (2026-12-11, run SC_ab): which console shots show the same picture, and where two pictures differ.
"""Group a run's screenshots into identical-looking sets and show where two sets differ (Pillow only).

  python tools/shot_halves.py RUN_DIR SHOT_NAME [SHOT_NAME ...]
Prints each shot's pixels apart (any channel more than 24 levels) from the first, groups the shots (500 pixels or
fewer apart = one group); with two groups of two or more, writes RUN_DIR/diff_x8.png (first shot of group B minus
first of group A, times 8) and RUN_DIR/side_by_side.png (a crop around the differing pixels, A left, B right,
brightened 2.5x).
"""
import os
import sys

from PIL import Image, ImageChops

run, names = sys.argv[1], sys.argv[2:]
imgs = [Image.open(os.path.join(run, n)).convert('RGB') for n in names]


def mask(a, b):
    d = ImageChops.difference(a, b)
    r, g, bl = d.split()
    m = ImageChops.lighter(ImageChops.lighter(r, g), bl)
    return m.point(lambda v: 255 if v > 24 else 0)


def apart(a, b):
    return mask(a, b).histogram()[255]


groups = []
for i, im in enumerate(imgs):
    for g in groups:
        if apart(imgs[g[0]], im) <= 500:
            g.append(i)
            break
    else:
        groups.append([i])
for k, g in enumerate(groups):
    print('group %d: %s' % (k, ', '.join(names[i] for i in g)))
for i in range(len(imgs)):
    print('%-16s %7d pixels apart from %s' % (names[i], apart(imgs[0], imgs[i]), names[0]))
big = [g for g in groups if len(g) >= 2]
if len(big) >= 2:
    a, b = imgs[big[0][0]], imgs[big[1][0]]
    m = mask(a, b)
    box = m.getbbox()
    print('groups 0 and 1: %d pixels above 24 levels; box %s' % (m.histogram()[255], box))
    ImageChops.difference(a, b).point(lambda v: min(255, v * 8)).save(os.path.join(run, 'diff_x8.png'))
    x0, y0, x1, y1 = box
    x0, y0 = max(0, x0 - 40), max(0, y0 - 40)
    x1, y1 = min(a.width, x1 + 40), min(a.height, y1 + 40)
    ca = a.crop((x0, y0, x1, y1)).point(lambda v: min(255, int(v * 2.5)))
    cb = b.crop((x0, y0, x1, y1)).point(lambda v: min(255, int(v * 2.5)))
    out = Image.new('RGB', (ca.width * 2 + 8, ca.height), (255, 255, 255))
    out.paste(ca, (0, 0))
    out.paste(cb, (ca.width + 8, 0))
    out.save(os.path.join(run, 'side_by_side.png'))
    print('wrote diff_x8.png and side_by_side.png (left %s, right %s; crop x %d-%d, y %d-%d)' % (
        names[big[0][0]], names[big[1][0]], x0, x1, y0, y1))
