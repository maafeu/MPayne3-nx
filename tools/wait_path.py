#!/usr/bin/env python3
"""The critical path of the game's frames, from a renut log's [wait trace] windows (kernel_wait_trace_ms with
kernel_wait_census_s, sdk/src/system/xobject.cpp).

MPayne3-nx (2026-12-15). A window holds every guest wait (begin, end, the thread's CPU time at both, what ended it) and
every set or release (time, thread, place) of some frames in a row. This walks back from the main thread's last event: to
the wait before it that blocked, over the wake-up to the thread that set the object, along that thread to its own last
blocking wait, and so on to the window's start. What lies on that path is what the frame time is made of: running time
(by thread and by the function chain where the piece ends), time a thread on the path was ready but had no core (wall
less CPU), and wake-ups. Work off the path costs no frame time (but for the cores and the cache it takes).

  python tools/wait_path.py ELF LOG... [--main REGEX] [--top 30] [--frames 4] [--show N] [--skip WINDOWS]
"""
import argparse
import bisect
import collections
import re
import subprocess

DKP = 'C:/devkitPro/devkitA64/bin/aarch64-none-elf-'
ap = argparse.ArgumentParser()
ap.add_argument('elf')
ap.add_argument('logs', nargs='+')
ap.add_argument('--main', default='^Main XThread')
ap.add_argument('--top', type=int, default=30)
ap.add_argument('--frames', type=int, default=4)
ap.add_argument('--show', type=int, default=0, help="print this many windows' paths piece by piece")
ap.add_argument('--skip', type=int, default=0, help='windows left out at the start of each log')
ap.add_argument('--ids', action='store_true', help='threads of one start address told apart by their handle')
ap.add_argument('--hist', action='store_true', help='how long the wake-ups on the path are, by thread')
a = ap.parse_args()

starts, syms = [], []
for line in subprocess.run([DKP + 'nm', '-n', '--defined-only', a.elf], capture_output=True,
                           text=True).stdout.splitlines():
    p = line.split()
    if len(p) == 3 and p[1] in 'TtWw':
        starts.append(int(p[0], 16))
        syms.append(p[2])
GUEST = re.compile(r'sub_([0-9A-F]{8})')
WRAPPERS = {'8304ED28', '82C65938', '82C65A78', '83059100', '82C77ED8', '82C658E0', '8304ECF0', '82C78338', '82C782A8'}


def guest(word):
    i = bisect.bisect_right(starts, word) - 1
    m = GUEST.search(syms[i]) if i >= 0 else None
    return m.group(1) if m else None


def chain(words, frames=a.frames):
    out = []
    for w in words:
        g = guest(w)
        if g and g not in WRAPPERS and (not out or out[-1] != g):
            out.append(g)
        if len(out) >= frames:
            break
    return ' < '.join(out) if out else '-'


def words(text):
    return [int(w, 16) for w in text.split() if w != '-']


HEAD = re.compile(r'\[wait trace\] window (\d+) of (\d+) ms: (\d+) events')
LAB = re.compile(r'\[wait trace\] L (\d+) (.*)$')
SIG = re.compile(r'\[wait trace\] S (-?\d+) ([0-9.-]+) ([0-9.]+) ([0-9A-F]{8}) \[([^\]]*)\]')
WAIT = re.compile(r'\[wait trace\] W (-?\d+) ([0-9.-]+) ([0-9.-]+) ([0-9.]+) ([0-9.]+) (\S+) (\d+) ([0-9A-F]{8}) (\d+) '
                  r'\[([^\]]*)\] \[([^\]]*)\]')
windows = []
for log in a.logs:
    here = []
    for line in open(log, encoding='utf-8', errors='replace'):
        if '[wait trace]' not in line:
            continue
        m = HEAD.search(line)
        if m:
            here.append({'ms': int(m.group(2)), 'label': {}, 'sig': [], 'wait': [], 'n': int(m.group(3))})
            continue
        if not here:
            continue
        w = here[-1]
        m = LAB.search(line)
        if m:
            w['label'][int(m.group(1))] = m.group(2)
            continue
        m = SIG.search(line)
        if m:
            w['sig'].append((float(m.group(2)), int(m.group(1)), float(m.group(3)), int(m.group(4), 16),
                             words(m.group(5))))
            continue
        m = WAIT.search(line)
        if m:
            w['wait'].append({'l': int(m.group(1)), 't0': float(m.group(2)), 't1': float(m.group(3)),
                              'c0': float(m.group(4)), 'c1': float(m.group(5)), 'type': m.group(6),
                              'n': int(m.group(7)), 'by': int(m.group(8), 16), 'out': m.group(9) != '0',
                              'h': words(m.group(10)), 'at': words(m.group(11))})
    windows += here[a.skip:]


def short(name):
    return re.sub(r' \([0-9A-F]{8}\)$', '', name)


total = collections.Counter()
rows = collections.Counter()
count = collections.Counter()
wakes = collections.defaultdict(list)
span = 0.0
for wi, w in enumerate(windows):
    waits = collections.defaultdict(list)
    for x in w['wait']:
        waits[x['l']].append(x)
    for v in waits.values():
        v.sort(key=lambda x: x['t1'])
    sigs = collections.defaultdict(list)
    for s in sorted(w['sig'], key=lambda s: s[0]):
        sigs[s[3]].append(s)
    mains = [l for l, n in w['label'].items() if re.search(a.main, n)]
    if not mains or not waits.get(mains[0]):
        continue
    cur = mains[0]
    last = waits[cur][-1]
    t, cpu, where = last['t0'], last['c0'], last['at']
    end = t
    pieces = []
    guard = 0
    while t > 0 and guard < 20000:
        guard += 1
        v = waits.get(cur, [])
        i = bisect.bisect_right([x['t1'] for x in v], t + 0.05) - 1
        hit = None
        while i >= 0:
            x = v[i]
            if x['t1'] - x['t0'] > 15.0 and x['t1'] <= t + 0.05:
                # The set that let it go: the last one of the object that ended it (a wait for all: of any of them).
                best = None
                for h in (x['h'] if x['n'] > 1 else [x['by'] or (x['h'][0] if x['h'] else 0)]):
                    lst = sigs.get(h, [])
                    k = bisect.bisect_right([s[0] for s in lst], x['t1']) - 1
                    while k >= 0 and lst[k][1] == cur:
                        k -= 1
                    if k >= 0 and lst[k][0] > x['t0'] and (best is None or lst[k][0] > best[0]):
                        best = lst[k]
                hit = (x, best)
                break
            i -= 1
        if hit is None:
            pieces.append(('run', cur, max(0.0, 0.0), t, None, where))
            break
        x, best = hit
        pieces.append(('run', cur, x['t1'], t, cpu - x['c1'], where))
        if best is None:
            pieces.append(('wait, no set seen', cur, x['t0'], x['t1'], None, x['at']))
            t, cpu, where = x['t0'], x['c0'], x['at']
        else:
            pieces.append(('wake', cur, best[0], x['t1'], None, x['at']))
            t, cpu, where, cur = best[0], best[2], best[4], best[1]
    span += end
    names = w['label']
    for kind, l, t0, t1, c, at in pieces:
        n = short(names.get(l, '?'))
        n = 'main' if re.search(a.main, n) else re.sub(r'#.*', '', n) + (' %d' % l if a.ids else '')
        d = t1 - t0
        if kind == 'run':
            busy = d if c is None else min(d, max(0.0, c))
            total['runs: ' + n] += busy
            total['no core: ' + n] += d - busy
            rows[(n, 'run', chain(at))] += busy
            rows[(n, 'no core', chain(at))] += d - busy
            count[(n, 'run', chain(at))] += 1
        else:
            total[kind + ': ' + n] += d
            if kind == 'wake':
                wakes[n].append(d)
            rows[(n, kind, chain(at))] += d
            count[(n, kind, chain(at))] += 1
    if wi < a.show:
        print('window %d: %d events, the path back from %.1f ms' % (wi, w['n'], end / 1000))
        for kind, l, t0, t1, c, at in pieces:
            print('  %8.2f - %8.2f  %6.2f ms  %-18s %-22s %s  %s' % (
                t0 / 1000, t1 / 1000, (t1 - t0) / 1000, kind, short(names.get(l, '?'))[:22],
                '' if c is None else 'cpu %5.2f' % (c / 1000), chain(at)))
if not span:
    raise SystemExit('no [wait trace] windows with the main thread in them')
print('%d windows, %.0f ms of path' % (len(windows), span / 1000))
for k, v in total.most_common():
    print('  %5.1f %%  %s' % (100 * v / span, k))
print()
for k, v in rows.most_common(a.top):
    print('  %5.1f %%  x%-5d %-12s %-18s %s' % (100 * v / span, count[k], k[0].replace('XT@', '')[:12], k[1], k[2]))
if a.hist:
    edges = [30, 60, 100, 200, 400, 800, 1600, 1e9]
    print('\nwake-ups on the path, us: count and share of the path under each edge')
    print('  %-14s' % '' + ''.join('%14s' % ('<%d' % e if e < 1e9 else 'more') for e in edges))
    for n, v in sorted(wakes.items(), key=lambda kv: -sum(kv[1])):
        low, cells = 0, []
        for e in edges:
            x = [d for d in v if low <= d < e]
            cells.append('%6d %5.1f %%' % (len(x), 100 * sum(x) / span))
            low = e
        print('  %-14s' % n[:14] + ''.join('%14s' % c for c in cells))
