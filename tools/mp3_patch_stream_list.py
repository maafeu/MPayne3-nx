#!/usr/bin/env python3
"""MPayne3-nx (2026-12-16): a lock on the streaming module's file maps (app/src/mpayne3_stream_list.cpp has the why).

Puts a Guard at the start of sub_821F89A8 (a file into a map: an entry from the shared pool) and sub_821F7C00 (a file
out of a map: its entry back to the pool). Both are called directly (__imp__), so a hook would not see them. No line is
added (gcc's profile knows a function by its line), so the files' other functions keep their trained profile.

Idempotent; stops when a function is not found once. tools/post_codegen.py takes it out first (--restore) and puts it in
at the end. A machine copy that holds one of the two would need it too: the tool stops if there is one.

2026-12-18, since the sync with the ultimate base at 14672d47: there are such copies now. The base's localize_native.py
makes callee copies of many more functions, among them sub_821F89A8 (in n_821F9010.h and n_824BE580.h) and
sub_821F7C00 (in n_824BD040.h, the loader's copy: one of the two threads the lock is for). A copy runs the function's
statements in its caller's copy and never enters the generated function, so the generated function's Guard alone no
longer covers every call (before the sync the tool stopped here, exit 1: "n_821F9010.h holds one of the functions").
Each copy of the two in app/generated/hot/n_*.h, its running form f_ (Fast, Logged, Counting) and its original
statements' form o_ (the guard's reference), gets the same Guard on its REX_FUNC_PROLOGUE line: the lock is held from
the first statement to the return in every form that runs the statements, as in the generated function (the copies are
the same statements; nothing else changes: with one thread at a time the same instructions on the same memory). Such a
header gets the Guard's declaration behind its "#pragma once" in an #ifndef of its own, the one place lines are added:
a shard compiles many headers in one unit, where a struct may be defined once only (the hot headers are written anew by
every codegen, and the copy patches add lines there too: mp3_patch_cloth.py's include, mp3_patch_bound.py's
declaration). The generated functions are patched as before. Still stops on a copy it does not know: a header with
other than one f_ and one o_ definition of a function, a definition without exactly one REX_FUNC_PROLOGUE line, a
header half patched, or an inline copy (inl_sub_...) of either function anywhere.

2026-12-19: five functions (FUNCS: sub_821F7CB0, the other way out of a map, and the teardown's two clears too), the
copies' heads with fixed_ctx's REX_CTX_NAME as well (the tool saw no copy after that step), and a header patched for fewer
functions gets the rest.

  python tools/mp3_patch_stream_list.py [--gen <generated folder>] [--restore | --check]
"""
import argparse
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '  // MP3-PATCH (tools/mp3_patch_stream_list.py)'
DECL = 'namespace mpayne3::stream_list { struct Guard { Guard(); ~Guard(); bool held; }; } '
# 2026-12-19 (the office restart, docs/ultimate-sync.md section 11): sub_821F7CB0 too, the same as sub_821F7C00 but for
# entries linked at +20, the form sub_821F89A8 (sub_821F8918) makes: the way a file asked for leaves its map during play
# (sub_821F7E68, sub_821F8DD8, sub_821F7D60, sub_821F7E08). Unguarded, it gave an entry back to the pool while the loader
# took one under the lock. And the two map clears of the module's teardown (sub_821F85F0), sub_821F79D8 and sub_821F7A90.
FUNCS = ['sub_821F89A8', 'sub_821F7C00', 'sub_821F7CB0', 'sub_821F79D8', 'sub_821F7A90']
GUARD = ' ::mpayne3::stream_list::Guard mp3_list_guard;'
# 2026-12-18, since the sync with the ultimate base at 14672d47: the machine copies' forms (tools/localize_native.py).
COPY_HEAD = (r'^(?:BANJO_HOT_ROOT_SPEC |\[\[gnu::always_inline\]\] )?static (?:inline )?void ([fo])_%s'
             r'\(PPCContext& __restrict (?:ctx|REX_CTX_NAME), [^\n]*\) \{\r?\n')  # (2026-12-19: fixed_ctx's name too)
DECL_GUARD = 'MPAYNE3_STREAM_LIST_GUARD_DECLARED'


def read(path):
    with open(path, encoding='utf-8', newline='') as f:
        return f.read()


def hot_block(nl):
    """The Guard's declaration in a hot header: once per compiled unit, whichever of its headers comes first."""
    return (f'#ifndef {DECL_GUARD}{MARK}{nl}#define {DECL_GUARD}{MARK}{nl}{DECL.rstrip()}{MARK}{nl}'
            f'#endif{MARK}{nl}')


def hot_copies(path, text):
    """2026-12-18, since the sync with the ultimate base at 14672d47: the copies of FUNCS in one hot header, None when it
    holds none. Returns (nl, [(start, end, plain, guarded, is_guarded)], is_guarded); stops on any other form."""
    name = os.path.basename(path)
    nl = '\r\n' if '\r\n' in text else '\n'
    plain, guarded = f'\tREX_FUNC_PROLOGUE();{nl}', f'\tREX_FUNC_PROLOGUE();{GUARD}{MARK}{nl}'
    copies = []
    for func in FUNCS:
        heads = list(re.finditer(COPY_HEAD % func, text, re.M))
        forms = sorted(m.group(1) for m in heads)
        if not heads:
            continue
        if forms != ['f', 'o']:
            sys.exit(f'mp3_patch_stream_list: {name} holds the forms {forms} of {func}, not one f_ and one o_: nothing '
                     'written')
        for m in heads:
            end = text.find(f'{nl}}}{nl}', m.end())
            if end < 0:
                sys.exit(f'mp3_patch_stream_list: the end of {m.group(1)}_{func} is not found in {name}: nothing written')
            body = text[m.end():end + len(nl)]
            np, ng = body.count(plain), body.count(guarded)
            if np + ng != 1:
                sys.exit(f'mp3_patch_stream_list: {m.group(1)}_{func} in {name} has {np} plain and {ng} guarded '
                         'REX_FUNC_PROLOGUE lines, not one: nothing written')
            at = m.end() + body.index(guarded if ng else plain)
            copies.append((at, at + len(guarded if ng else plain), plain, guarded, ng == 1))
    if not copies:
        return None
    block = hot_block(nl)
    once = f'#pragma once{nl}'
    if text.count(once) != 1:
        sys.exit(f'mp3_patch_stream_list: {name} has not one "#pragma once": nothing written')
    has_block = text.count(block)
    # 2026-12-19: a header patched for fewer functions (the list grew) gets the rest; a guarded copy with no declaration
    # is still refused.
    if has_block > 1 or (any(g for *_, g in copies) and not has_block):
        sys.exit(f'mp3_patch_stream_list: {name} is half patched (declaration {has_block}, copies '
                 f'{[g for *_, g in copies]}): nothing written')
    return nl, copies, bool(has_block)


def hot_patch(text, nl, copies, restore, has_block):
    """Each copy's REX_FUNC_PROLOGUE line guarded (or put back), the declaration behind "#pragma once" added when
    missing (or taken out). From the end, so the earlier places keep their offsets."""
    for at, end, plain, guarded, _ in sorted(copies, reverse=True):
        text = text[:at] + (plain if restore else guarded) + text[end:]
    block, once = hot_block(nl), f'#pragma once{nl}'
    if restore:
        return text.replace(block, '', 1)
    if has_block:
        return text
    p = text.index(once) + len(once)
    return text[:p] + block + text[p:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', default=os.path.join(ROOT, 'app', 'generated'))
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--check', action='store_true', help='exit 1 when a function is not patched (writes nothing)')
    a = ap.parse_args()
    texts = {p: read(p) for p in sorted(glob.glob(os.path.join(a.gen, 'renut_recomp.*.cpp')))}
    state = []
    for name in FUNCS:
        head = f'DEFINE_REX_FUNC({name}) {{'
        found = [p for p, t in texts.items() if head in t]
        if len(found) != 1 or texts[found[0]].count(head) != 1:
            sys.exit(f'mp3_patch_stream_list: {name} found in {len(found)} files: nothing written')
        path = found[0]
        text = texts[path]
        nl = '\r\n' if '\r\n' in text else '\n'
        plain = f'{head}{nl}\tREX_FUNC_PROLOGUE();{nl}'
        guarded = (f'{DECL}{head}{MARK}{nl}\tREX_FUNC_PROLOGUE();{GUARD}{MARK}{nl}')
        is_plain, is_guarded = text.count(plain) == 1, text.count(guarded) == 1
        if is_plain == is_guarded:
            sys.exit(f'mp3_patch_stream_list: {name} has not the form expected in {os.path.basename(path)}: '
                     'nothing written')
        if any(st[0] == path for st in state):
            sys.exit(f'mp3_patch_stream_list: {name} shares {os.path.basename(path)} with another guarded function (the '
                     'Guard would be declared twice there): nothing written')
        state.append((path, name, plain, guarded, is_guarded))
    # 2026-12-18, since the sync with the ultimate base at 14672d47: the machine copies (they used to stop the tool).
    hot = []
    hot_texts = {p: read(p) for p in sorted(glob.glob(os.path.join(a.gen, 'hot', '*.h')))}
    for p, t in list(texts.items()) + list(hot_texts.items()) if not a.restore else []:
        inline = [n for n in FUNCS if f'inl_{n}' in t or f'REX_INL({n})' in t]
        if inline:
            sys.exit(f'mp3_patch_stream_list: {os.path.basename(p)} holds an inline copy of {", ".join(inline)}, which '
                     'this tool does not guard: nothing written')
    for p, t in hot_texts.items():
        if not any(n in t for n in FUNCS) or (a.restore and MARK not in t):
            continue  # (--restore: only the headers this tool wrote to; the others need nothing taken out)
        got = hot_copies(p, t)
        if got:  # (a header that only names them, a comment or a call of the generated function, needs nothing)
            hot.append((p, *got))
    if a.check:
        bad = [n for _, n, _, _, g in state if not g]
        bad += [f'{sum(not cg for *_, cg in c)} copies in {os.path.basename(p)}' for p, _, c, g in hot
                if not g or not all(cg for *_, cg in c)]
        print('mp3_patch_stream_list: ' + (f'not patched: {", ".join(bad)}' if bad else
                                           f'all {len(FUNCS)} functions patched, and {sum(len(c) for _, _, c, _ in hot)} copies'))
        sys.exit(1 if bad else 0)
    for path, name, plain, guarded, is_guarded in state:
        if is_guarded == (not a.restore):
            if not a.restore:  # (2026-12-18: says so; --restore stays quiet, as before)
                print(f'mp3_patch_stream_list: {name} already guarded in {os.path.basename(path)}')
            continue
        text = read(path)
        text = text.replace(guarded, plain) if a.restore else text.replace(plain, guarded)
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(text)
        print(f'mp3_patch_stream_list: {name} {"restored" if a.restore else "guarded"} in {os.path.basename(path)}')
    for path, nl, copies, is_guarded in hot:
        done = all(cg for *_, cg in copies) and is_guarded
        if (done and not a.restore) or (a.restore and not is_guarded):
            if not a.restore:
                print(f'mp3_patch_stream_list: {len(copies)} copies already guarded in {os.path.basename(path)}')
            continue
        text = hot_patch(hot_texts[path], nl, copies, a.restore, is_guarded)
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(text)
        print(f'mp3_patch_stream_list: {len(copies)} copies {"restored" if a.restore else "guarded"} in '
              f'{os.path.basename(path)}')


if __name__ == '__main__':
    main()
