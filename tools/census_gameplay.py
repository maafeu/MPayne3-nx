#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): the gameplay part of a PC census run (tools/cg13_census.ps1), for the porting prompt's
step 7 ("in gameplay, not menus"). The "[census] near-exact ..." and "[census] ssasr ..." lines are cumulative from the
start of the run, so the gameplay counts are the last line's numbers minus those of the last line before gameplay
began. Gameplay begins at the first line matching --start (default: the first EDRAM depth restore, which in Max Payne 3
is the first gameplay frame; docs/MPayne3-notes.md).

  python -I tools/census_gameplay.py out/pc_runs/census_play/census_play.log [--start REGEX]

For each kind of cumulative census line: its numbers before gameplay, at the end, and the difference, number by number
(the line's text with the gameplay difference put in place of each number).
"""
import argparse
import re

STAMP = re.compile(r'^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\]')
CENSUS = re.compile(r'\[census\] ((?:near-exact|ssasr)[^:]*\(cumulative\)[^:]*): (.*)$')
NUMBER = re.compile(r'-?\d+(?:\.\d+)?(?:e[+-]\d+)?')
# Numbers that are part of a counter's name, not counts: left as they are.
LABEL = re.compile(r'#\d+|INT_MIN / -1|\d+-bit|other than 1\b|one ulp|\d+ samples at')


def counts(text):
    """The count numbers of a census line: (start, end, value) for each number outside a label."""
    labels = [m.span() for m in LABEL.finditer(text)]
    out = []
    for m in NUMBER.finditer(text):
        if any(s <= m.start() < e for s, e in labels):
            continue
        out.append((m.start(), m.end(), float(m.group(0))))
    return out


def with_counts(text, values):
    """The line with its count numbers replaced by 'values', in order."""
    parts, at = [], 0
    for (s, e, _), v in zip(counts(text), values):
        parts.append(text[at:s])
        parts.append('%d' % v if float(v).is_integer() else '%g' % v)
        at = e
    parts.append(text[at:])
    return ''.join(parts)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('log')
    ap.add_argument('--start', default=r'EDRAM depth restore \(sasrt_renut_depth_restore\)')
    a = ap.parse_args()
    start = re.compile(a.start)
    before, last = {}, {}
    began = None
    for line in open(a.log, encoding='utf-8', errors='replace'):
        m = STAMP.match(line)
        if not m:
            continue
        if began is None and start.search(line):
            began = m.group(1)
        c = CENSUS.search(line)
        if not c:
            continue
        kind, text = c.group(1), c.group(2).rstrip()
        if began is None:
            before[kind] = (m.group(1), text)
        last[kind] = (m.group(1), text)
    if began is None:
        print('no line matches --start: the run never reached gameplay')
        return 1
    print('gameplay from %s' % began)
    for kind, (when, text) in last.items():
        b_when, b_text = before.get(kind, ('(start)', None))
        now = [v for _, _, v in counts(text)]
        then = [v for _, _, v in counts(b_text)] if b_text else [0.0] * len(now)
        if len(then) != len(now):
            print('%s: the line changed shape between %s and %s' % (kind, b_when, when))
            continue
        shown = with_counts(text, [now[i] - then[i] for i in range(len(now))])
        print('%s, gameplay (%s .. %s): %s' % (kind, b_when[11:19], when[11:19], shown))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
