#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): this port's folder on the console's SD card made and filled, through the base's
tools/switch_remote.py, imported from the base (not copied): its card-path check sd_path, which refuses anything
outside --root, and its connections (ftp_retry, ftp_put_file, ftp_sizes: a connection a file, with retries). The base's
tool has no folder command, and the user asked for this port's folder on the console to be made (2026-12-03). Nothing
on the card is deleted or renamed here; only folders under --root are made and files there written.

    python -B tools/console_sd.py --host IP --root /switch/MPayne3 mkdir [REMOTE]
    python -B tools/console_sd.py --host IP --root /switch/MPayne3 sync LOCAL_DIR REMOTE [--skip NAME ...]

mkdir: the folder (relative to --root; none: --root itself) and the folders above it inside --root.
sync: every folder of LOCAL_DIR made under REMOTE and every file whose size on the card differs from the local one
uploaded (a run that stopped goes on where it stopped), a progress line every 25 files or 60 s. --skip leaves out the
folders and files of that name (for instance the disc's $SystemUpdate, the Xbox's own update, which the game never reads).
The base's tools folder: SWITCH_REMOTE_TOOLS, else renut-ultimate/base-new/tools on the user's desktop.
"""
import os
import sys
import time

sys.dont_write_bytecode = True  # the base is read-only: no __pycache__ written there
BASE_TOOLS = os.environ.get('SWITCH_REMOTE_TOOLS') or os.path.join(
    os.path.expanduser('~'), 'Desktop', 'renut-ultimate', 'base-new', 'tools')
sys.path.insert(0, BASE_TOOLS)
import switch_remote as sr  # noqa: E402


def make_one(host, full):
    """One folder (a full card path already checked by sd_path): made when it is not there."""
    def run(f):
        try:
            f.cwd(full)
            return 'there'
        except sr.error_perm:
            f.mkd(full)
            return 'made'
    return sr.ftp_retry(host, run)


def mkdir(host, remote=''):
    full = sr.sd_path(remote)
    rel = full[len(sr.SD_ROOT):].strip('/')
    parts = rel.split('/') if rel else []
    for i in range(len(parts) + 1):
        path = sr.sd_path('/'.join(parts[:i]))
        print('mkdir', path, make_one(host, path))
    return full


def sync(host, local, remote, skip):
    mkdir(host, remote)
    total = sum(os.path.getsize(os.path.join(d, n)) for d, ds, ns in os.walk(local)
                for n in ns if n not in skip and not any(s in skip for s in os.path.relpath(d, local).split(os.sep)))
    t0 = last = time.time()
    sent = files = kept = 0
    for dirpath, dirnames, filenames in os.walk(local):
        dirnames[:] = sorted(d for d in dirnames if d not in skip)
        rel = os.path.relpath(dirpath, local).replace(os.sep, '/')
        rdir = remote.rstrip('/') if rel == '.' else remote.rstrip('/') + '/' + rel
        full_dir = sr.sd_path(rdir)
        if rel != '.':
            make_one(host, full_dir)
        try:
            have = sr.ftp_sizes(host, full_dir)
        except Exception:
            have = {}
        for name in sorted(filenames):
            if name in skip:
                continue
            path = os.path.join(dirpath, name)
            size = os.path.getsize(path)
            if have.get(name) == size:
                kept += 1
                sent += size
                continue
            # MPayne3-nx (2026-12-03, disc 1 at 66 %): sys-ftpd-light runs out of sockets after many transfers and
            # answers 451 to every PASV for a while (the base's appendix A), longer than switch_remote's own retries:
            # wait a minute and send the file again, up to 10 times, before giving up.
            for attempt in range(10):
                try:
                    sr.ftp_put_file(host, path, sr.sd_path(rdir + '/' + name))
                    break
                except Exception as e:  # noqa: BLE001 (ftplib's temporary errors and dropped connections)
                    if attempt == 9:
                        raise
                    print('%s: %s; again in 60 s (%d of 10)' % (name, e, attempt + 2), flush=True)
                    time.sleep(60)
            sent += size
            files += 1
            now = time.time()
            if files % 25 == 0 or now - last >= 60:
                last = now
                print('%5.1f %% %8.1f MB of %8.1f MB, %d files sent, %d already there, %.1f MB/s' % (
                    100.0 * sent / max(total, 1), sent / 1e6, total / 1e6, files, kept,
                    (sent - 0) / 1e6 / max(now - t0, 1e-3)), flush=True)
    print('done: %d files sent, %d already there, %.1f MB in %.0f s' % (files, kept, sent / 1e6, time.time() - t0),
          flush=True)


def main():
    args = sys.argv[1:]
    host = sr.host_of(args)
    sr.SD_ROOT = sr.root_of(args)
    if not sr.SD_ROOT:
        sys.exit('no port folder: pass --root /switch/<port>')
    skip = set()
    while '--skip' in args:
        i = args.index('--skip')
        skip.add(args[i + 1])
        del args[i:i + 2]
    if not args:
        sys.exit(__doc__)
    cmd, rest = args[0], args[1:]
    if cmd == 'mkdir':
        mkdir(host, rest[0] if rest else '')
    elif cmd == 'sync' and len(rest) == 2:
        sync(host, rest[0], rest[1], skip)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
