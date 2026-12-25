#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): puts the race probe's macros (app/src/cpu/hot/mp3_race_probe.h) into the generated prelude
app/generated/renut_pch.h for the one PC build that uses them (-DMP3_RACE_PROBE=1, its own build folder), and takes them
out again with the file's old time, so that no other build folder sees a change.

  python tools/race_probe_pch.py on | off
"""
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCH = os.path.join(ROOT, 'app', 'generated', 'renut_pch.h')
KEEP = os.path.join(ROOT, 'out', 'renut_pch.h.before_race_probe')
READ_AT = '#define REX_RAW_ADDR(x) (base + (u32)(x) + REX_PHYS_HOST_OFFSET(x))\n'
WRITE_AT = '#endif  // REX_CARD\n'
READ = '''#if defined(MP3_RACE_PROBE)  // tools/race_probe_pch.py
#include "%s"
#undef REX_PHYS_HOST_OFFSET
#define REX_PHYS_HOST_OFFSET(addr) mp3_probe_read_((u32)(addr))
#endif
''' % os.path.join(ROOT, 'app', 'src', 'cpu', 'hot', 'mp3_race_probe.h').replace('\\', '/')
WRITE = '''#if defined(MP3_RACE_PROBE)  // tools/race_probe_pch.py
#undef REX_CARD
#define REX_CARD(ea) (mp3_probe_write_((u32)(ea)), (void)(*(u8*)(base + ((u32)(ea) >> 12)) = 0))
#endif
'''


def main():
    if sys.argv[1:] == ['on']:
        if os.path.exists(KEEP):
            sys.exit('race_probe_pch: already on')
        with open(PCH, encoding='utf-8', newline='') as f:
            text = f.read()
        if text.count(READ_AT) != 1 or text.count(WRITE_AT) != 1:
            sys.exit('race_probe_pch: the anchors are not found once: nothing written')
        shutil.copy2(PCH, KEEP)
        text = text.replace(READ_AT, READ + READ_AT).replace(WRITE_AT, WRITE_AT + WRITE)
        with open(PCH, 'w', encoding='utf-8', newline='') as f:
            f.write(text)
        print('race_probe_pch: on')
    elif sys.argv[1:] == ['off']:
        if not os.path.exists(KEEP):
            sys.exit('race_probe_pch: not on')
        shutil.copy2(KEEP, PCH)
        os.remove(KEEP)
        print('race_probe_pch: off (the file and its time as before)')
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
