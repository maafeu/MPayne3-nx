#!/usr/bin/env python3
"""MPayne3-nx (2026-12-04): a table by 3D height from a console log of a dynamic-resolution test run.

The base's "[renut] dynamic resolution: 3D at N lines" lines say when the height changed; each "[renut] 10.0 s:" line
covers the 10 s before its time stamp. A 10 s line whose window holds no change is counted for the height of that
window; windows across a change, and those with fewer than --min-draws draws a frame (menus, loading), are left out.

--drop-retry (2026-12-04, 11:30): the moving script (out/console_PGO2_T2.toml) gets Max killed about a minute after
it starts firing; the retry screen (black, "RETRY / QUIT") keeps drawing the frozen scene behind it, about 900 draws a
frame, so --min-draws alone counts it as play. It is told by the GPU profile's "draws 1280x720 color" at exactly 5.0
draws a frame in three GPU profile blocks in a row (play has 9.0, the hotel 10.0, the kill's slow motion 6-7, the
closing HOME press 7). Each such stretch (a run may retry and die again) is left out: the 10 s lines that end after
the block before its first and up to 10 s after its last (stretches under 40 s apart taken as one).

usage: steps_table.py LOG [--start-height 720] [--min-draws 1000] [--drop-retry]
"""
import argparse
import re
import sys
from datetime import datetime

TS = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\]")
TEN = re.compile(r"\[renut\] 10\.0 s: (\d+) game frames \(([\d.]+) fps\), render thread busy ([\d.]+) ms a frame"
                 r".*?GPU ([\d.]+) ms a frame.*?; (\d+) draws")
PACE = re.compile(r"frame pacing .*?10\.0 s: (\d+) game frames, mean ([\d.]+) ms .*?1 % low ([\d.]+) fps")
DYN = re.compile(r"\[renut\] dynamic resolution: 3D at (\d+) lines")
GPU_HEAD = re.compile(r"GPU profile: [\d.]+ ms per frame over \d+ frames")
GPU_ROW = re.compile(r"^\s+[\d.]+ ms  (.*?)(?:  \(([\d.]+) draws a frame\))?\s*$")


def stamp(line):
    m = TS.match(line)
    return datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f").timestamp() if m else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--start-height", type=int, default=720)
    ap.add_argument("--min-draws", type=int, default=1000)
    ap.add_argument("--drop-retry", action="store_true")
    a = ap.parse_args()

    changes = []  # (time, height)
    tens = []  # (time, frames, fps, rt, gpu, draws)
    paces = []  # (time, low1)
    blocks = []  # GPU profile blocks: [time, HUD draws a frame or None, 3D drawn]
    block = None
    with open(a.log, encoding="utf-8", errors="replace") as f:
        for line in f:
            t = stamp(line)
            if t is None:
                if block is not None:
                    m = GPU_ROW.match(line)
                    if m and m.group(1) == "draws 1280x720 color":
                        block[1] = float(m.group(2) or 0)
                    elif m and m.group(1) == "draws 800x800 depth" and m.group(2):
                        block[2] = True
                    elif not m:
                        block = None
                continue
            block = None
            if GPU_HEAD.search(line):
                block = [t, None, False]
                blocks.append(block)
                continue
            m = DYN.search(line)
            if m:
                changes.append((t, int(m.group(1))))
                continue
            m = TEN.search(line)
            if m:
                tens.append((t, int(m.group(1)), float(m.group(2)), float(m.group(3)), float(m.group(4)),
                             int(m.group(5))))
                continue
            m = PACE.search(line)
            if m:
                paces.append((t, float(m.group(3))))

    def height_at(t):
        h = a.start_height
        for ct, ch in changes:
            if ct <= t:
                h = ch
        return h

    spans = []  # (from, to): the retry screen's stretches, 10 s lines ending inside one left out (--drop-retry)
    if a.drop_retry:
        three_d = [b for b in blocks if b[2]]
        i = 0
        while i + 2 < len(three_d):
            if all(b[1] == 5.0 for b in three_d[i:i + 3]):
                j = i
                while j + 1 < len(three_d) and three_d[j + 1][1] == 5.0:
                    j += 1
                # a block covers the 10 s before its stamp: the stretch runs from the block before its first to its
                # last block's stamp plus the 10 s a line covers
                start = three_d[i - 1][0] if i > 0 else three_d[i][0] - 10.0
                spans.append((start, three_d[j][0] + 10.0))
                i = j + 1
            else:
                i += 1
        # a stray block inside the retry screen (one at 7.1 draws a frame, its hint's text, in run MV_unc) does not end
        # it: stretches less than 40 s apart are one (a retry's load and new play take longer)
        merged = []
        for s, e in spans:
            if merged and s - merged[-1][1] < 40.0:
                merged[-1] = (merged[-1][0], e)
            else:
                merged.append((s, e))
        spans = merged
        for s, e in spans:
            print(f"retry screen: 10 s lines ending from {datetime.fromtimestamp(s).strftime('%H:%M:%S')} to "
                  f"{datetime.fromtimestamp(e).strftime('%H:%M:%S')} left out")
        if not spans:
            print("no retry screen found")

    rows = {}
    order = []
    print("time      height  fps     GPU ms  render ms  1% low  draws/frame")
    for t, frames, fps, rt, gpu, draws in tens:
        per_frame = draws / frames if frames else 0
        if per_frame < a.min_draws:
            continue
        if any(s < t <= e for s, e in spans):
            continue
        if any(t - 10.0 < ct <= t for ct, _ in changes):
            continue
        h = height_at(t)
        low = next((l for pt, l in paces if abs(pt - t) < 1.0), float("nan"))
        print(f"{datetime.fromtimestamp(t).strftime('%H:%M:%S')}  {h:6d}  {fps:6.2f}  {gpu:6.2f}  {rt:9.2f}  "
              f"{low:6.2f}  {per_frame:8.0f}")
        if h not in rows:
            rows[h] = []
            order.append(h)
        rows[h].append((fps, gpu, rt, low))
    print()
    print("height  windows  fps     GPU ms  render ms  1% low")
    for h in sorted(rows, reverse=True):
        r = rows[h]
        n = len(r)
        avg = [sum(x[i] for x in r) / n for i in range(4)]
        print(f"{h:6d}  {n:7d}  {avg[0]:6.2f}  {avg[1]:6.2f}  {avg[2]:9.2f}  {avg[3]:6.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
