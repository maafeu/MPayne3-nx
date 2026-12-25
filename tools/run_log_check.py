#!/usr/bin/env python3
# MPayne3-nx (2026-12-15): stops a comparison from reading the log of a discarded console run.
"""The level runs launch again into LNNb when a docked start came up with stock clocks (about one in seven); the first
launch's folder LNN stays. Its log looks like any other, only slower: run R30's nightclub control read from L03 gave
-22 ms a frame, from L03b -2.67. The comparison tools call check(LOG) and stop on such a log.
"""
import glob
import os
import re
import sys


def problem(log):
    """None, or why this log must not be compared."""
    folder = os.path.dirname(os.path.abspath(log))
    if glob.glob(folder + 'b' + os.sep + 'renut_*.log'):
        return 'a discarded launch: the run was repeated in ' + os.path.basename(folder) + 'b'
    prof = os.path.join(folder, 'rex_profile.log')
    if os.path.exists(prof):
        with open(prof, encoding='utf-8', errors='replace') as f:
            cpus = [float(x) for x in re.findall(r'clocks: CPU ([0-9.]+) MHz', f.read())]
        # the first reports are the start-up's: the ninth is play. 1581 is handheld, 1020 is stock.
        if cpus and cpus[min(8, len(cpus) - 1)] < 1500:
            return 'stock clocks: CPU %.1f MHz' % cpus[min(8, len(cpus) - 1)]
    elif os.path.exists(os.path.join(folder, 'launched.txt')):
        return 'no rex_profile.log yet: the run is not finished, its clocks are not known'
    return None


def check(*logs):
    if os.environ.get('RUN_LOG_ANY') == '1':
        return
    bad = [(log, problem(log)) for log in logs]
    bad = [(log, why) for log, why in bad if why]
    for log, why in bad:
        print('%s: %s (RUN_LOG_ANY=1 reads it all the same)' % (log, why), file=sys.stderr)
    if bad:
        sys.exit(2)


if __name__ == '__main__':
    check(*sys.argv[1:])
    print('ok')
