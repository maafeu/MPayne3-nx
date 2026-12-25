#!/usr/bin/env python3
"""MPayne3-nx (2026-12-19, diagnostic): tell the game's restart requests apart.

The game restarts itself (XamLoaderLaunchTitle of its own executable, no launch data) from its fatal-error paths:
sub_82C62E50 and sub_82C62E20 call the relaunch (sub_821E0000, then sub_8304D5E8, the XamLoaderLaunchTitle thunk),
and four other functions call sub_8304D5E8 themselves (sub_821E52C0, sub_821E5870, sub_821E5C00, sub_8304D700).
Neither restart function takes a reason, and the generated code keeps no link register, so the log could not say
which of the ~200 call sites asked.

This tool puts a mark in the context's link register just before each such call, on the same line and inside braces
(`{ ctx.lr = 0x7E50xxxx; sub_82C62E50(ctx, base); }`): no new line, no new block, so the PGO profile's line numbers
and control flow stay as they are. The restart functions save the link register in their frame and restore it, so
XamLoaderLaunchTitle (sdk/src/kernel/xam/xam_info.cpp's log line) sees the mark of the site that asked. The calls
of sub_8304D5E8 inside the two restart functions are not marked (they would cover the caller's mark).

    python tools/mp3_mark_restart_sites.py [--gen app/generated] [--map out/restart_sites.txt] [--check] [--note]

The map lists each mark with its file, line, enclosing function and callee. Run it on a tree after post_codegen.py.
--note (on a marked tree): each mark also calls mp3_restart_note (app/src/mpayne3_restart_note.cpp) with the mark,
which logs the game's fatal message: the restart functions take a printf format in r3 and its arguments after it,
and print nothing. A declaration at block scope and the call, on the mark's line.
A diagnostic only: a tree with the marks is not a release tree.
"""
import argparse
import glob
import os
import re
import sys

RESTART = ('82C62E50', '82C62E20')
THUNK = '8304D5E8'
HEAD = re.compile(r'^(?:DEFINE_REX_FUNC\w*\((?:__imp__)?sub_([0-9A-F]{8})\)'
                  r'|PPC_FUNC_IMPL\((?:__imp__)?sub_([0-9A-F]{8})\)'
                  r'|(?:BANJO_HOT_ROOT_SPEC |\[\[gnu::always_inline\]\] )?static (?:inline )?void [fo]_([0-9A-F]{8})\b)',
                  re.M)
CALL = re.compile(r'((?:REX_MUSTTAIL return )?(?:__imp__)?sub_(%s|%s|%s)\((ctx|REX_CTX_NAME), base\);)'
                  % (RESTART[0], RESTART[1], THUNK))
MARKED = re.compile(r'\{ (?:ctx|REX_CTX_NAME)\.lr = 0x7E5[0-9A-F]{5}ull; ')
BASE_MARK = 0x7E500000


def files(gen):
    out = []
    for pat in ('*.cpp', '*.h', '*/*.h', '*/*.inc', '*.inc'):
        out += glob.glob(os.path.join(gen, pat))
    return sorted(set(out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', default='app/generated')
    ap.add_argument('--map', default='out/restart_sites.txt')
    ap.add_argument('--check', action='store_true', help='count the marks; change nothing')
    ap.add_argument('--note', action='store_true', help='on a marked tree: each mark also calls mp3_restart_note')
    a = ap.parse_args()
    if a.note:
        mark_re = re.compile(r'\{ (ctx|REX_CTX_NAME)\.lr = 0x(7E5[0-9A-F]{5})ull; (?!void mp3_restart_note)')
        notes = 0
        for p in files(a.gen):
            text = open(p, encoding='utf-8', newline='').read()
            new, k = mark_re.subn(lambda m: '{ %s.lr = 0x%sull; void mp3_restart_note(PPCContext&, uint8_t*, unsigned); '
                                            'mp3_restart_note(%s, base, 0x%su); ' % (m[1], m[2], m[1], m[2]), text)
            if k:
                if new.count('\n') != text.count('\n'):
                    sys.exit('line count changed in ' + p)
                open(p, 'w', encoding='utf-8', newline='').write(new)
                notes += k
        print('mp3_mark_restart_sites --note: %d marks now call mp3_restart_note' % notes)
        return
    n = 0
    rows = []
    changed = 0
    already = 0
    for p in files(a.gen):
        text = open(p, encoding='utf-8', newline='').read()
        if not CALL.search(text):
            continue
        heads = [(m.start(), m.group(1) or m.group(2) or m.group(3)) for m in HEAD.finditer(text)]
        out = []
        last = 0
        for m in CALL.finditer(text):
            before = [h for h in heads if h[0] < m.start()]
            func = before[-1][1] if before else '?'
            callee = m.group(2)
            if callee == THUNK and func in RESTART:
                continue
            line_start = text.rfind('\n', 0, m.start()) + 1
            if MARKED.search(text[max(line_start, m.start() - 40):m.start()]):
                already += 1
                continue
            n += 1
            mark = BASE_MARK + n
            line = text.count('\n', 0, m.start()) + 1
            rows.append('%08X %s:%d in sub_%s calls sub_%s' % (mark, os.path.relpath(p, a.gen).replace('\\', '/'),
                                                               line, func, callee))
            out.append(text[last:m.start()])
            out.append('{ %s.lr = 0x%08Xull; %s }' % (m.group(3), mark, m.group(1)))
            last = m.end()
        if out:
            out.append(text[last:])
            new = ''.join(out)
            if new.count('\n') != text.count('\n'):
                sys.exit('line count changed in ' + p)
            if not a.check:
                open(p, 'w', encoding='utf-8', newline='').write(new)
            changed += 1
    if a.check:
        print('mp3_mark_restart_sites: %d sites unmarked, %d marked' % (n, already))
        return
    if rows:
        os.makedirs(os.path.dirname(a.map) or '.', exist_ok=True)
        open(a.map, 'w', encoding='utf-8').write('\n'.join(rows) + '\n')
    print('mp3_mark_restart_sites: %d sites marked in %d files (%d were marked already); map %s'
          % (n, changed, already, a.map))


if __name__ == '__main__':
    main()
