#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): the console launch of this morning's runs, one step a call, so that a screenshot is read
between them (the user's rule: before pressing A on the Home menu, read the selected tile's name on a screenshot;
after the launch, check the running title; on a wrong title, stop pressing).

  python -B tools/console_launch.py home SHOT.jpg       the running title and a screenshot (no press)
  python -B tools/console_launch.py right SHOT.jpg      one right on the Home menu (no A; only with no title running),
                                                        then a screenshot: since 2026-12-05 11:56 MP1's tile is first
                                                        and Arkanoid second
  python -B tools/console_launch.py hbmenu SHOT.jpg     R held, A on the selected Home tile (read first: Arkanoid's),
                                                        R let go; the title; 14 x right to Max Payne 3; a screenshot
  python -B tools/console_launch.py go                  A on hbmenu's selected entry (read first: Max Payne 3), the
                                                        launch time and the running title after 8 s

Only sys-botbase presses and pixelPeek through the base's switch_remote.py (imported read-only, as console_watch.py).
The host from --host, else switch_remote's own lookup.
"""
import os
import sys
import time

sys.dont_write_bytecode = True
BASE_TOOLS = os.environ.get('SWITCH_REMOTE_TOOLS') or os.path.join(
    os.path.expanduser('~'), 'Desktop', 'renut-ultimate', 'base-new', 'tools')
sys.path.insert(0, BASE_TOOLS)
import switch_remote as sr  # noqa: E402

HBMENU_TITLE = 0x010091D01597C000  # the Arkanoid tile's title, which hbmenu runs under after the R-takeover
RIGHTS_TO_PORT = 14  # hbmenu's entries from tinfoil to "Max Payne 3" (this morning's runs)


def title(bot):
    words = bot.ask('getTitleID', timeout=8).split()
    try:
        return int(words[-1], 16) if words else 0
    except ValueError:
        return 0


def main():
    args = sys.argv[1:]
    host = None
    if '--host' in args:
        i = args.index('--host')
        host = args[i + 1]
        del args[i:i + 2]
    host = host or sr.host_of([])
    step = args[0]
    bot = sr.Bot(host)
    try:
        if step == 'home':
            print('title %016X' % title(bot))
            print('shot', bot.shot(args[1]))
        elif step == 'right':
            t = title(bot)
            if t != 0:
                sys.exit('title %016X is running, not the Home menu: no press' % t)
            bot.send('click DRIGHT')
            time.sleep(1.0)
            print('shot', bot.shot(args[1]))
        elif step == 'hbmenu':
            bot.send('press R')
            time.sleep(0.4)
            bot.send('click A')
            time.sleep(2.5)
            bot.send('release R')
            time.sleep(2.5)
            t = title(bot)
            print('title %016X' % t)
            if t != HBMENU_TITLE:
                sys.exit('not hbmenu\'s title: no more presses')
            for _ in range(RIGHTS_TO_PORT):
                bot.send('click DRIGHT')
                time.sleep(0.25)
            time.sleep(1.0)
            print('shot', bot.shot(args[1]))
        elif step == 'go':
            t = title(bot)
            if t != HBMENU_TITLE:
                sys.exit('title %016X is not hbmenu\'s: no press' % t)
            bot.send('click A')
            launched = time.time()
            print('launched-at %.3f' % launched)
            time.sleep(8.0)
            print('title %016X' % title(bot))
        else:
            sys.exit('steps: home, right, hbmenu, go')
    finally:
        bot.close()


if __name__ == '__main__':
    main()
