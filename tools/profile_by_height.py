#!/usr/bin/env python3
"""MPayne3-nx (2026-12-04): a console profile's thread CPU by 3D height, for a dynamic-resolution test run.

The profile (logs/rex/rex_profile.log) has a report every 10 s but no clock; report k covers seconds 10(k-1) to 10k
after the process started, which is the first line of the run's renut log. The log's "[renut] dynamic resolution: 3D
at N lines" lines say when the height changed. A report whose 10 s hold a change, or whose game rate is under
--min-fps (menus, loading), is left out. For each height: the reports' mean game fps, process CPU, and each thread's
CPU (threads keyed by their id within the run; the busiest --threads of them shown with their names). Only gameplay:
the log's 10 s line nearest each report must have --min-draws draws a frame (tools/steps_table.py's filter).

The profiler's clock starts later than the log and drifts against it (its reports are not exactly 10 s of wall time),
so one offset fits the long steps best: trust the heights the run spends the most windows at, and take frame rates
from tools/steps_table.py (the profiler's own "game fps" reads about 9 % above the log's at every height).

usage: profile_by_height.py LOG PROFILE [--start-height 720] [--min-fps 20] [--threads 8] [--min-draws 1000]
"""
import argparse
import collections
import re
import sys
from datetime import datetime

TS = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\]")
DYN = re.compile(r"\[renut\] dynamic resolution: 3D at (\d+) lines")
REPORT = re.compile(r'^==== ([\d.]+) s \| mode: (\S+) \| game ([\d.]+) fps \| CPU total (\d+)%')
THREAD = re.compile(r'^-- thread (\d+) "([^"]*)": CPU ([\d.]+)%')
TEN = re.compile(r"\[renut\] 10\.0 s: (\d+) game frames \(([\d.]+) fps\).*?; (\d+) draws")


def stamp(line):
    m = TS.match(line)
    return datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f").timestamp() if m else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('log')
    ap.add_argument('profile')
    ap.add_argument('--start-height', type=int, default=720)
    ap.add_argument('--min-fps', type=float, default=20.0)
    ap.add_argument('--threads', type=int, default=8)
    ap.add_argument('--min-draws', type=int, default=1000)
    a = ap.parse_args()

    start = None
    changes = []
    tens = []  # (second, fps, draws a frame) of the log's 10 s lines
    with open(a.log, encoding='utf-8', errors='replace') as f:
        for line in f:
            t = stamp(line)
            if t is None:
                continue
            if start is None:
                start = t
            m = DYN.search(line)
            if m:
                changes.append((t - start, int(m.group(1))))
                continue
            m = TEN.search(line)
            if m:
                frames = int(m.group(1))
                tens.append((t - start, float(m.group(2)), int(m.group(3)) / frames if frames else 0.0))

    reports = []  # (end second, fps, cpu, {tid: (name, cpu)})
    cur = None
    elapsed = 0.0
    with open(a.profile, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = REPORT.match(line)
            if m:
                if cur:
                    reports.append(cur)
                elapsed += float(m.group(1))
                cur = (elapsed, float(m.group(3)), int(m.group(4)), {})
                continue
            m = THREAD.match(line)
            if m and cur:
                cur[3][int(m.group(1))] = (m.group(2), float(m.group(3)))
    if cur:
        reports.append(cur)

    def height_at(s):
        h = a.start_height
        for cs, ch in changes:
            if cs <= s:
                h = ch
        return h

    # The profiler's clock starts later than the log's first line (about 20 s in run UB_steps): the offset is the
    # shift, 0-60 s, at which the reports' game rates follow the log's 10 s rates best (Pearson correlation).
    # Gameplay windows only (the menus' 60 fps in both would line up at any shift).
    play = [x for x in tens if x[2] >= a.min_draws]

    def corr(d):
        pairs = []
        for end, fps, _, _ in reports:
            if end <= 10.0 or fps > 1000:
                continue
            near = min(play, key=lambda x: abs(x[0] - (end + d)), default=None)
            if near is not None and abs(near[0] - (end + d)) <= 3.0:
                pairs.append((fps, near[1]))
        if len(pairs) < 5:
            return -2.0
        n = len(pairs)
        mx = sum(p[0] for p in pairs) / n
        my = sum(p[1] for p in pairs) / n
        sxy = sum((p[0] - mx) * (p[1] - my) for p in pairs)
        sx = sum((p[0] - mx) ** 2 for p in pairs) ** 0.5
        sy = sum((p[1] - my) ** 2 for p in pairs) ** 0.5
        return sxy / (sx * sy) if sx and sy else -2.0
    offset = max(range(0, 61), key=corr)
    print(f"profile clock offset {offset} s (correlation {corr(offset):.3f})")
    reports = [(end + offset, fps, cpu, threads) for end, fps, cpu, threads in reports]

    by = collections.defaultdict(list)
    for end, fps, cpu, threads in reports:
        if fps < a.min_fps or end <= 10.0:
            continue
        # the log's 10 s line nearest the report's end: gameplay only (its draws a frame), as tools/steps_table.py
        near = min(tens, key=lambda x: abs(x[0] - end), default=None)
        if near is None or abs(near[0] - end) > 5.0 or near[2] < a.min_draws:
            continue
        if any(end - 10.0 < cs <= end for cs, _ in changes):
            continue
        by[height_at(end)].append((fps, cpu, threads))

    names = {}
    for h in sorted(by, reverse=True):
        rows = by[h]
        n = len(rows)
        fps = sum(r[0] for r in rows) / n
        cpu = sum(r[1] for r in rows) / n
        tot = collections.Counter()
        for r in rows:
            for tid, (name, c) in r[2].items():
                tot[tid] += c
                names[tid] = name
        top = tot.most_common(a.threads)
        print(f"{h:4d} lines: {n:2d} reports, {fps:6.2f} fps, process CPU {cpu:5.1f} %")
        print('      ' + '  '.join(f"{names[t][:15]} {c / n:5.1f}" for t, c in top))
    return 0


if __name__ == '__main__':
    sys.exit(main())
