#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): the rest of one console run after the checked launch (the base's appendix A, steps 4-5).
The game presses its own buttons (the run's toml carries input_script / input_script_sticks), so this only watches:
a screenshot at each --shots time (seconds from the launch; the same times in every run of an A/B, since each
pixelPeek stalls the game about 250 ms), the running title read before each one, and at --seconds the game closed
(HOME, X, A) and the port's logs folder downloaded into OUT_DIR/logs.

    python -B tools/console_watch.py OUT_DIR --title 0100... --launched-at EPOCH [--seconds 300] [--shots 20,45,...]

On any other running title it stops: no press, no close (the base's rule: on a wrong title, stop pressing).
Only sys-botbase presses and pixelPeek, and the card's port folder through switch_remote.py's own checks.
The base's tools folder: SWITCH_REMOTE_TOOLS, else renut-ultimate/base-new/tools on the user's desktop (imported, not
copied: its card-path check stays the one in force).
"""
import argparse
import os
import subprocess
import sys
import time

sys.dont_write_bytecode = True  # the base is read-only: no __pycache__ written there
BASE_TOOLS = os.environ.get('SWITCH_REMOTE_TOOLS') or os.path.join(
    os.path.expanduser('~'), 'Desktop', 'renut-ultimate', 'base-new', 'tools')
sys.path.insert(0, BASE_TOOLS)
import switch_remote as sr  # noqa: E402


def title_of(host):
    """The running title, on a connection of its own (one per action: no socket left idle between shots)."""
    bot = sr.Bot(host)
    try:
        words = bot.ask('getTitleID', timeout=8).split()
    finally:
        bot.close()
    try:
        return int(words[-1], 16) if words else 0
    except ValueError:
        return 0


def shot(host, path):
    bot = sr.Bot(host)
    try:
        return bot.shot(path)
    finally:
        bot.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--title', required=True, help='the running title the launch was checked to be (hex)')
    ap.add_argument('--launched-at', type=float, required=True, help='the launch time (time.time())')
    ap.add_argument('--seconds', type=float, default=300.0)
    ap.add_argument('--shots', default='20,40,60,80,100,130,200,280')
    ap.add_argument('--host', default=None)
    ap.add_argument('--root', default=None)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    host = a.host or sr.host_of([])
    want = int(a.title, 16)
    log = open(os.path.join(a.out, 'watch.txt'), 'a', encoding='utf-8')

    def say(text):
        line = '%6.1f s  %s' % (time.time() - a.launched_at, text)
        print(line, flush=True)
        log.write(line + '\n')
        log.flush()

    # 2026-12-10 (run HH_steps): started from Git Bash without MSYS_NO_PATHCONV=1, `--root /switch/MPayne3` arrives as
    # "C:/Program Files/Git/switch/MPayne3", and the log fetch at the end was refused by switch_remote.py's card-path
    # check after a whole run. The card path is taken back from its "/switch/" on and the change written in watch.txt;
    # without one, the run is still watched and closed, and only the fetch is left out.
    root = a.root
    if root and not root.startswith('/switch/'):
        k = root.replace('\\', '/').find('/switch/')
        fixed = root.replace('\\', '/')[k:] if k >= 0 else None
        say('--root %r is not a card path (a Git Bash path conversion?): %s'
            % (root, 'using %s' % fixed if fixed else 'the logs will not be fetched'))
        root = fixed
    for t in sorted(float(s) for s in a.shots.split(',') if s.strip()):
        if t >= a.seconds:
            break
        wait = a.launched_at + t - time.time()
        if wait > 0:
            time.sleep(wait)
        now = title_of(host)
        if now != want:
            say('running title %016X, not %016X: stopped, nothing pressed' % (now, want))
            return 1
        path = os.path.join(a.out, 'shot_%03ds.jpg' % int(t))
        say('shot %s (%d bytes)' % (os.path.basename(path), shot(host, path)))
    wait = a.launched_at + a.seconds - time.time()
    if wait > 0:
        time.sleep(wait)
    now = title_of(host)
    if now != want:
        say('running title %016X at the end, not %016X: not closed by this tool' % (now, want))
        return 1
    shot(host, os.path.join(a.out, 'shot_end.jpg'))
    bot = sr.Bot(host)
    try:
        for button, pause in (('HOME', 2.0), ('X', 1.5), ('A', 4.0)):
            bot.send('click ' + button)
            time.sleep(pause)
    finally:
        bot.close()
    say('closed (HOME, X, A); running title now %016X' % title_of(host))
    if a.root and not root:
        say('get logs: left out (no card path)')
        return 1
    cmd =[sys.executable, '-B', os.path.join(BASE_TOOLS, 'switch_remote.py'), '--host', host]
    if root:
        cmd += ['--root', root]
    env = dict(os.environ, MSYS_NO_PATHCONV='1')
    r = subprocess.run(cmd + ['get', 'logs', os.path.join(a.out, 'logs')], env=env, capture_output=True, text=True)
    say('get logs: exit %d %s' % (r.returncode, (r.stdout + r.stderr).strip()[-300:]))
    return r.returncode


if __name__ == '__main__':
    raise SystemExit(main())
