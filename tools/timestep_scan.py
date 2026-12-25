#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): does the game's update follow the frame time? (the mpayne3_frame_lock check)

At 30 fps a variable time step is about 0.033 s; at 60 fps about 0.0167 s. A fixed one stays at 1/30 whatever the
frame rate, and the game then runs twice as fast at 60. This reads the running PC build's static data (the image's
range, 0x82000000-0x83A00000: RAGE keeps fwTimer's fields there) with ReadProcessMemory, read only.

  python tools/timestep_scan.py scan OUT.json [--lo 0.026 --hi 0.040] [--snaps 4]
      big-endian floats inside [lo, hi] at every snapshot (0.4 s apart), with whether they changed between snapshots
  python tools/timestep_scan.py read IN.json [--snaps 4]
      the same addresses now (run it while the other frame rate runs)
"""
import argparse
import json
import os
import struct
import sys
import time

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import guest_mem  # noqa: E402

LO_VA, HI_VA = 0x82000000, 0x83A00000
CHUNK = 0x100000


def snapshot(g):
    out = {}
    for va in range(LO_VA, HI_VA, CHUNK):
        try:
            data = g.read(va, CHUNK)
        except Exception:
            continue
        if not data:
            continue
        n = len(data) // 4
        for i, v in enumerate(struct.unpack('>%df' % n, data[:n * 4])):
            out[va + 4 * i] = v
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['scan', 'read'])
    ap.add_argument('path')
    ap.add_argument('--lo', type=float, default=0.026)
    ap.add_argument('--hi', type=float, default=0.040)
    ap.add_argument('--snaps', type=int, default=4)
    ap.add_argument('--pid', type=int)
    ap.add_argument('--base', type=lambda s: int(s, 0), default=0x100000000)
    a = ap.parse_args()
    pid = a.pid or guest_mem.renut_pid()
    g = guest_mem.Guest(pid, a.base)
    if a.cmd == 'scan':
        snaps = []
        for _ in range(a.snaps):
            snaps.append(snapshot(g))
            time.sleep(0.4)
        cands = {}
        for addr, v in snaps[0].items():
            vals = [s.get(addr) for s in snaps]
            if all(x is not None and a.lo <= x <= a.hi for x in vals):
                cands['%08X' % addr] = vals
        varying = {k: v for k, v in cands.items() if len(set(v)) > 1}
        json.dump({'lo': a.lo, 'hi': a.hi, 'candidates': cands}, open(a.path, 'w'), indent=0)
        print('%d addresses in [%g, %g] at all %d snapshots; %d of them changing:' % (len(cands), a.lo, a.hi, a.snaps,
                                                                                     len(varying)))
        for k, v in list(varying.items())[:40]:
            print('  %s  %s' % (k, ' '.join('%.5f' % x for x in v)))
    else:
        cands = json.load(open(a.path))['candidates']
        rows = {k: [] for k in cands}
        for _ in range(a.snaps):
            for k in cands:
                d = g.read(int(k, 16), 4)
                rows[k].append(struct.unpack('>f', d)[0] if d and len(d) == 4 else float('nan'))
            time.sleep(0.4)
        for k, then in cands.items():
            changing = len(set(then)) > 1
            print('  %s %s  then %s  now %s' % (k, 'changing' if changing else 'steady  ',
                                               ' '.join('%.5f' % x for x in then),
                                               ' '.join('%.5f' % x for x in rows[k])))


if __name__ == '__main__':
    main()
