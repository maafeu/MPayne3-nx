#!/usr/bin/env python3
"""Sum a renut log's [wait census] lines (kernel_wait_census_s, sdk/src/system/xobject.cpp) per thread and per place.

MPayne3-nx (2026-12-11). Each census line keys a thread's waits on the code addresses found on its host stack above
the wait (offsets into the ELF: waitreg::ScanHostReturns), since this build's generated code keeps no guest link
register. This names them with the unstripped ELF's symbols and shows the guest functions among them (the generated
code's sub_X, n_X::f_sub_X, __imp__sub_X), nearest first; SDK frames are dropped unless --all.

  python tools/wait_census_log.py ELF LOG [--from S] [--to S] [--threads REGEX] [--top 12] [--frames 5] [--all]
--from/--to: seconds after the census's "on" line (the periods whose header falls inside).
"""
import argparse
import bisect
import collections
import re
import subprocess
from datetime import datetime

DKP = 'C:/devkitPro/devkitA64/bin/aarch64-none-elf-'

ap = argparse.ArgumentParser()
ap.add_argument('elf')
ap.add_argument('log')
ap.add_argument('--from', dest='t0', type=float, default=0)
ap.add_argument('--to', dest='t1', type=float, default=1e9)
ap.add_argument('--threads', default='.')
ap.add_argument('--top', type=int, default=12)
ap.add_argument('--frames', type=int, default=5)
ap.add_argument('--all', action='store_true')
ap.add_argument('--each', action='store_true',
                help='MPayne3-nx (2026-12-12): each thread apart (its #suffix and handle kept), not summed by name')
a = ap.parse_args()

starts, syms = [], []
out = subprocess.run([DKP + 'nm', '-n', '--defined-only', a.elf], capture_output=True, text=True).stdout
for line in out.splitlines():
    p = line.split()
    if len(p) == 3 and p[1] in 'TtWw':
        starts.append(int(p[0], 16))
        syms.append(p[2])
dem = subprocess.run([DKP + 'c++filt'], input='\n'.join(syms), capture_output=True, text=True).stdout.split('\n')
GUEST = re.compile(r'(?:__imp__)?sub_[0-9A-F]{8}')


def name(off):
    i = bisect.bisect_right(starts, off) - 1
    if i < 0:
        return '?', False
    s = dem[i]
    g = GUEST.search(s)
    if g and ('banjo::hot' in s or s.startswith('sub_') or s.startswith('__imp__sub_') or 'f_sub_' in s):
        return g.group(0).replace('__imp__', ''), True
    s = re.sub(r'\(.*', '', s).replace('(anonymous namespace)', 'anon')
    for _ in range(3):
        s = re.sub(r'<[^<>]*>', '', s)
    return s.split('::')[-1] if len(s) > 40 else s, False


def chain(words):
    out = []
    for w in words.split():
        if w == '-':
            continue
        n, guest = name(int(w, 16))
        if guest or a.all:
            if not out or out[-1] != n:
                out.append(n)
        if len(out) >= a.frames:
            break
    return ' < '.join(out) if out else '(no guest frame)'


TS = re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\].*?\[(t\d+)\] \[wait census\] (.*)$')
HEAD = re.compile(r'^(\S.*) \(system id (\d+)\): ([0-9.]+) s, ([0-9.]+) ms a second waiting, (\d+) waits and (\d+) polls')
ENT = re.compile(r'^\s+([0-9.]+) ms/s\s+(\d+) waits/s\s+(\d+) polls/s\s+(\d+) timeouts/s\s+max\s+([0-9.]+) ms\s+(\S+) '
                 r'([0-9A-F]{8})(?: \(\+(\d+)\))?\s+at \[([^\]]*)\]\s+(.*)$')
SET = re.compile(r'^set by (.*) \[([^\]]*)\] \((\d+) of (\d+)\)$')
start = None
cur = {}
periods = collections.Counter()
total = collections.defaultdict(float)
rows = collections.defaultdict(lambda: [0.0, 0.0, 0.0, 0.0, 0.0, collections.Counter(), collections.Counter()])
for line in open(a.log, encoding='utf-8', errors='replace'):
    m = TS.match(line)
    if not m:
        continue
    t = datetime.strptime(m.group(1)[:23], '%Y-%m-%d %H:%M:%S.%f').timestamp()
    tag, rest = m.group(2), m.group(3)
    if rest.startswith('on:'):
        start = t
        continue
    if start is None:
        start = t
    h = HEAD.match(rest)
    if h:
        thread = h.group(1)
        if not a.each:
            thread = re.sub(r' \([0-9A-F]{8}\)$', '', thread)
            thread = re.sub(r'#[0-9A-F]+$', '', thread)
        ok = a.t0 <= t - start <= a.t1 and re.search(a.threads, thread)
        cur[tag] = (thread, ok)
        if ok:
            periods[thread] += 1
            total[thread] += float(h.group(4))
        continue
    e = ENT.match(rest)
    if e and tag in cur and cur[tag][1]:
        thread = cur[tag][0]
        key = (thread, chain(e.group(9)))
        r = rows[key]
        r[0] += float(e.group(1))
        r[1] += float(e.group(2))
        r[2] += float(e.group(3))
        r[3] += float(e.group(4))
        r[4] = max(r[4], float(e.group(5)))
        s = SET.match(e.group(10))
        if s:
            setter = re.sub(r' \([0-9A-F]{8}\)$', '', s.group(1))
            setter = re.sub(r'#[0-9A-F]+$', '', setter)
            r[5]['%s: %s' % (setter, chain(s.group(2)))] += int(s.group(3))
        r[6]['%s%s' % (e.group(6), ' x%d' % (int(e.group(8)) + 1) if e.group(8) else '')] += 1

for thread in sorted(periods, key=lambda n: -total[n] / max(1, periods[n])):
    n = periods[thread]
    print('== %s: %d periods (summed over threads of that name), %.1f ms a second waiting a period' % (
        thread, n, total[thread] / n))
    for k in sorted((k for k in rows if k[0] == thread), key=lambda k: -rows[k][0])[:a.top]:
        r = rows[k]
        print('  %6.2f ms/s %5.0f waits/s %5.0f polls/s %5.0f t/o/s max %5.1f ms  %s' % (
            r[0] / n, r[1] / n, r[2] / n, r[3] / n, r[4], '/'.join(x for x, _ in r[6].most_common(2))))
        print('      at   %s' % k[1])
        for setter, c in r[5].most_common(2):
            print('      set  %s  (%d)' % (setter, c))
