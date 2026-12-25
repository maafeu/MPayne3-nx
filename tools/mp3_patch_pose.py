#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the animation poses' inner loops, several bones at once (exact): calls put into the fast forms
of five bulk copies (tools/localize_native.py).

  - app/generated/hot/n_82CFA8B8.h and n_82CFBAD0.h (a clip's tracks read): in front of each call of sub_82D4A090 and
    sub_82D49BD0, mpayne3::pose::Quat / Vector, which takes the track or declines; in front of the clip's release (three
    places each) mpayne3::pose::End, which does the arithmetic of the tracks that still wait;
  - app/generated/hot/n_82D1A2C0.h and n_82CC6480.h (matrices to a pose and back): in front of the loop over the prepared
    list, mpayne3::pose::FromMatrices / ToMatrices, which does the loop or declines; with mpayne3_pose_verify the loop runs
    and is compared at its end;
  - app/generated/hot/n_82D1BDB8.h (a scaled pose on top of another): the same with mpayne3::pose::AddScaled.

app/src/cpu/hot/mp3_pose_natives.h has the description; it holds declarations only (a function body in front of these
functions would number them anew and part them from their trained profile, pgo-inplace).

The copies' statements, and the instructions of the three track functions that the natives stand for, are checked by their
SHA-1 first: if they are not the ones this was written for, nothing is written and the script fails. Idempotent: a patched
file is left as it is. tools/post_codegen.py runs it.

  python tools/mp3_patch_pose.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when one of the five exists and is not patched (writes nothing).
"""
import glob
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-POSE'
NL = '  ' + MARK + '\n'
FAST = 'if constexpr (std::is_same_v<S, ::banjo::hot::Fast>) '
DECL = '\tREX_CARD_RUN_DECL\n'

# 2026-12-18, since the sync with the ultimate base at 14672d47 (before: b93ecdfb..., 8fc7e235..., 54e58fed..., 2f834142...,
# c7bd6ad9...). Every difference was read (old tree out/gen_before_sync less the MP3-POSE lines, against the new one):
#   - all: the roots' heads start with BANJO_HOT_ROOT_SPEC (fast() below); callee copies take the root's rex_card_run and
#     their returns no longer flush cards; restores of saved registers are REX_LOAD_D_*_R and REX_LR_WRITE_SAME (the same
#     loads); a store to the stack and its load again are forwarded (l_r9.u64 = l_f10.u64 /*fwd*/: the same bits);
#     repeated card marks of one page are gone (REX_CARD(r31 + 12) after REX_CARD(r31 + 0), and in the callees). The
#     natives mark the pages of every store they make themselves (app/src/mpayne3_pose.cpp, Page and REX_CARD), so none
#     of these marks is theirs to make;
#   - more callees are copies (the clip's release sub_82CC1BF0, sub_82D4B578, sub_82C632F0, sub_82C63360, ...), and a
#     callee copy's vector registers are the root's locals where they were t_ temporaries written back after each call:
#     the roots now write them back at their return (the loops: entry values when the native did the loop, as ctx was
#     left before; all volatile but v26-v31, which sub_825F94E0 changes and nothing after the loop reads);
#   - register write-backs moved from the return onto the paths into it. The clip readers' track calls store fewer
#     registers before the call (f1, r1, r3, r4, r5: the four arguments and the stack) and load the volatile ones after it,
#     r1 no longer: clip() and loop() below say what that means for the jumps the natives add;
#   - sub_82D1BDB8: a vspltw of an lvlx is the base's REX_LOAD_SPLAT into rex_uv0, inside the loop and used on the next
#     line only (loop() checks that no rex_uv the loop sets is read outside it).
# The three track functions' instructions (TRACKS) are the same.
COPIES = {  # file: (kind, the functions whose statements count, SHA-1)
    '82CFA8B8': ('clip', ('82CFA8B8',), '03f2798324ea83ae360f715c5d46bfa1416b9fc7'),
    '82CFBAD0': ('clip', ('82CFBAD0',), '0d597b8be344e5d743bf3f402b98239e9250de7c'),
    '82D1A2C0': ('from', ('82D1A2C0', '825F94E0'), 'b71a08a03884931b9b02f292eb95ef96ef40e817'),
    '82CC6480': ('to', ('82CC6480', '825F8018'), '52e96b76ba3f2163d6b4014ff2fa05849c6d1fc8'),
    '82D1BDB8': ('add', ('82D1BDB8', '8248E3D0', '82305380', '82FADD08', '82FADDE8', '8248E0F8', '82305410', '82FAE098',
                         '82FADED8'), '700a55831209494e586c844cb9e83387e1cfa6c8'),
}
TRACKS = {  # the generated functions the natives stand for (their PPC instructions)
    '82D4A090': '861196c4fe4fb101ffaf60b391a5df8168c92630',
    '82D49BD0': '98f4a47f61476eb7a07a93ccb12b767a8d82cf1d',
    '82D48188': '068cd422243bef9e567e495e1086052c8f28c931',
}
LOOPS = {  # kind: the loop's label, its end, the registers (the object, the list, the kinds, the offsets, the count)
    'from': ('loc_82D1A36C:\n', 'loc_82D1A640', ('r31', 'r26', 'r25', 'r24', 'r23'), 'FromMatrices(ctx, base, &mp3_j)',
             'LoopCheck(base, false)'),
    'to': ('loc_82CC6524:\n', 'loc_82CC6780', ('r30', 'r31', 'r29', 'r27', 'r25'), 'ToMatrices(ctx, base, &mp3_j)',
           'LoopCheck(base, true)'),
    'add': ('loc_82D1BE38:\n', 'loc_82D1C11C', ('r24', 'r23', 'r29', 'r28', 'r25'),
            'AddScaled(ctx, base, &mp3_j, f31.f64)', 'AddCheck(base)'),
}


def fail(msg):
    sys.exit(f'mp3_patch_pose: {msg}; this is not the code the patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_pose_natives.h and the new code, then fix the anchors)')


def fast(text, name):
    # 2026-12-18, since the sync with the ultimate base at 14672d47: a root's head starts with BANJO_HOT_ROOT_SPEC (empty,
    # or [[gnu::always_inline]] inline in place); only the head's spelling, the statements are fingerprinted.
    m = re.search(r'^(?:BANJO_HOT_ROOT_SPEC )?(?:\[\[gnu::always_inline\]\] )?static (?:inline )?void f_sub_%s\([^\n]*\) \{\n'
                  % name, text, re.M)
    if not m:
        fail(f'the fast form f_sub_{name} is not found')
    end = text.find('\n}\n', m.end())
    if end < 0:
        fail(f'the end of f_sub_{name} is not found')
    return m.end(), text[m.end():end + 1]


def sha(lines):
    return hashlib.sha1('\n'.join(lines).encode()).hexdigest()


def statements(bodies):
    keep = []
    for body in bodies:
        for line in body.splitlines():
            line = line.strip()
            if line and not line.startswith('//') and not line.startswith('s.Hit('):
                keep.append(re.sub(r'\s+', ' ', line))
    return keep


def track_stores(line):
    """2026-12-18, since the sync with the ultimate base at 14672d47: the registers a track's real call stores into ctx in
    front of it (now f1, r1, r3, r4, r5), as the same statements. The base's generator now leaves out a store when ctx
    already holds the register (it counts the call's stores, r1 above all, as done after it), so the native's jump past
    the call makes them too: ctx then holds what it holds after the call, r1 (not volatile) included. The loads after the
    call are not made: all are volatile registers (f0-f13, r3-r12, v48-v63), whose leftovers the natives do not reproduce
    (as before the sync, when the jump skipped them too)."""
    m = re.match(r'\t\{ if \(s\.Open\(\)\) return; ((?:ctx\.\w+ = l_\w+; )+)REX_CARD_FLUSH\(\); sub_82D(?:4A090|49BD0)'
                 r'\(ctx, base\); (?:l_\w+ = ctx\.\w+; )+\}$', line)
    if not m:
        fail('a track\'s call is not the store, call and load line it was')
    stores = m.group(1)
    for reg_a, reg_b in re.findall(r'ctx\.(\w+) = l_(\w+);', stores):
        if reg_a != reg_b:
            fail(f'a track\'s call stores l_{reg_b} into ctx.{reg_a}')
    if 'ctx.r1 = l_r1; ' not in stores:
        fail('a track\'s call does not store r1')
    loads = re.findall(r'l_(\w+) = ctx\.\1;', line[m.end(1):])
    keep = {'r1', 'r2'} | {f'r{i}' for i in range(13, 32)} | {f'f{i}' for i in range(14, 32)} | \
        {f'v{i}' for i in list(range(14, 32)) + list(range(64, 128))}
    if any(x in keep for x in loads):
        fail('a track\'s call loads a register that is not volatile')
    return stores


def clip(body):
    if body.count(DECL) != 1:
        fail('a clip reader\'s first statement is not found once')
    body = body.replace(DECL, DECL + '\t[[maybe_unused]] ::mpayne3::pose::Quats mp3_q;' + NL + '\t' + FAST +
                        '::mpayne3::pose::Begin(base, __imp__sub_82D4A090, __imp__sub_82D49BD0, &mp3_q);' + NL)
    lines = body.split('\n')
    out, tracks, ends = [], 0, 0
    for i, line in enumerate(lines):
        m = re.search(r' sub_(82D4A090|82D49BD0)\(ctx, base\);', line)
        if m:
            after = re.match(r'\t?(?:goto )?(loc_[0-9A-F]{8})[;:]$', lines[i + 1])
            if not after:
                fail('what follows a track\'s call is not a label')
            native = 'Quat' if m.group(1) == '82D4A090' else 'Vector'
            stores = track_stores(line)
            out.append('\t' + FAST + '{  ' + MARK)
            out.append(f'\t\tif (mp3_q.on && ::mpayne3::pose::{native}(ctx, base, l_r1.u32, l_r3.u32, l_r4.u32, l_r5.u32, '
                       f'float(l_f1.f64), &mp3_q)) {{ {stores}goto {after.group(1)}; }}  ' + MARK)
            out.append('\t}  ' + MARK)
            tracks += 1
        # 2026-12-18, since the sync with the ultimate base at 14672d47: the clip's release (sub_82CC1BF0) is a callee copy
        # here, no longer a real call. End stays where it was, in front of "r3 = r1 + 88" and the first of the two
        # releases (the same instructions); it adds no jump, so nothing on the way is left out.
        if line == '\tl_r3.s64 = l_r1.s64 + 88;' and any(x.startswith('\t{ f_sub_82CC1BF0(ctx, base, s, ')
                                                          for x in lines[i + 1:i + 3]):
            out.append('\t' + FAST + '{  ' + MARK)
            out.append('\t\tif (mp3_q.on) ::mpayne3::pose::End(ctx, base, &mp3_q);  ' + MARK)
            out.append('\t}  ' + MARK)
            ends += 1
        out.append(line)
    if (tracks, ends) != (6, 3):
        fail(f'a clip reader has {tracks} track calls and {ends} ends, not 6 and 3')
    return '\n'.join(out)


def exit_stores(body, label, end):
    """2026-12-18, since the sync with the ultimate base at 14672d47: the base's generator writes registers back on the
    paths into a label (if (cr6.eq) { ctx.f1 = l_f1; ...; goto end; }) where it wrote them at the return. The native's
    jump to the loop's end joins those paths, so it writes back what they write (one list, or none: from and to have
    none). Every such register is a local the code in front of the loop does not change (checked below), and the native
    leaves ctx's registers as they are (only fpscr's mode), so these are the values on entry, the same that the return
    wrote back on this path before the sync."""
    lists = set(re.findall(r'\{ ((?:ctx\.\w+ = l_\w+; )+)goto %s; \}' % end, body))
    if len(lists) > 1:
        fail(f'the paths into {end} write back different registers')
    if not lists:
        return ''
    stores = lists.pop()
    front = body[:body.index(label)]
    for reg_a, reg_b in re.findall(r'ctx\.(\w+) = l_(\w+);', stores):
        if reg_a != reg_b:
            fail(f'a path into {end} stores l_{reg_b} into ctx.{reg_a}')
        # its declaration from ctx, then only reads on the right of a plain assignment (f31.f64 = l_f1.f64;
        # l_r11.u64 = REX_LOAD_D_U32(l_r3.u32, 0);): no call, no address taken
        uses = re.findall(r'^.*\bl_%s\b.*$' % reg_a, front, re.M)
        decl = f'\tPPC{"V" if reg_a[0] == "v" else ""}Register l_{reg_a} = ctx.{reg_a};'
        reads = [re.match(r'\t([\w.]+) = ([^;]*);$', u) for u in uses[1:]]
        if not uses or uses[0] != decl or not all(
                r and 'l_' + reg_a not in r.group(1) and not re.search(r'(?:&|\*\)) *l_%s\b' % reg_a, r.group(2))
                and 'f_sub_' not in r.group(2) for r in reads):
            fail(f'l_{reg_a} changes in front of the {end} loop')
    return stores


def loop(body, kind):
    label, end, regs, native, check = LOOPS[kind]
    if body.count(DECL) != 1 or body.count(label) != 1 or body.count(end + ':\n') != 1:
        fail(f'the {kind} loop\'s anchors are not found once')
    # 2026-12-18, since the sync with the ultimate base at 14672d47: a vector load is put into a rex_uv temporary and
    # used a line later (sub_82D1BDB8, in the loop). No rex_uv the native's jump skips may be read outside the loop.
    inside = body[body.index(label):body.index(end + ':\n')]
    for uv in set(re.findall(r'\brex_uv\d+\b', body)):
        outside = re.findall(r'^.*\b%s\b.*$' % uv, body.replace(inside, ''), re.M)
        if any(not re.match(r'\t(?:\[\[maybe_unused\]\] )?simde__m128i (?:rex_uv\d+, )*%s(?:, rex_uv\d+)*;$' % uv, x)
               for x in outside):
            fail(f'{uv} is used outside the {kind} loop')
    stores = exit_stores(body, label, end)
    self_, list_, kinds, offsets, count = regs
    call = (
        '\t' + FAST + '{' + NL +
        '\t\t::mpayne3::pose::Loop mp3_j;' + NL +
        f'\t\tmp3_j.self = {self_}.u32;' + NL +
        f'\t\tmp3_j.list = {list_}.u32;' + NL +
        f'\t\tmp3_j.kinds = {kinds}.u32;' + NL +
        f'\t\tmp3_j.offsets = {offsets}.u32;' + NL +
        f'\t\tmp3_j.count = {count}.s32;' + NL +
        (f'\t\tif (::mpayne3::pose::{native}) goto {end};' if not stores else
         f'\t\tif (::mpayne3::pose::{native}) {{ {stores}goto {end}; }}') + NL +
        '\t\tmp3_check = mp3_j.check;' + NL +
        '\t}' + NL)
    body = body.replace(DECL, DECL + '\t[[maybe_unused]] bool mp3_check = false;' + NL)
    body = body.replace(label, call + label)
    return body.replace(end + ':\n', end + ':\n\t' + FAST + '{' + NL +
                        f'\t\tif (mp3_check) ::mpayne3::pose::{check};' + NL + '\t}' + NL)


def patch(name, text):
    kind, parts, want = COPIES[name]
    got = sha(statements([fast(text, p)[1] for p in parts]))
    if '--print-sha' in sys.argv:
        print(name, got)
        return text
    if got != want:
        fail(f'n_{name}.h\'s statements have SHA-1 {got}, not {want}')
    start, body = fast(text, name)
    body2 = clip(body) if kind == 'clip' else loop(body, kind)
    text = text[:start] + body2 + text[start + len(body):]
    space = f'namespace banjo::hot::n_{name} {{\n'
    if text.count(space) != 1:
        fail(f'n_{name}.h\'s namespace does not open once')
    head = '#include "cpu/hot/mp3_pose_natives.h"' + '  ' + MARK + ' (tools/mp3_patch_pose.py; declarations only)\n'
    if kind == 'clip':
        head += 'REX_EXTERN(__imp__sub_82D4A090);' + NL + 'REX_EXTERN(__imp__sub_82D49BD0);' + NL
    return text.replace(space, head + space)


def check_tracks(gen):
    left = dict(TRACKS)
    for path in sorted(glob.glob(os.path.join(gen, 'renut_recomp.*.cpp'))):
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        for name in list(left):
            head = f'DEFINE_REX_FUNC(sub_{name}) {{\n'
            if head not in text:
                continue
            start = text.index(head) + len(head)
            body = text[start:text.index('\n}\n', start)]
            code = [re.sub(r'\s+', ' ', x.strip()[3:]) for x in body.splitlines()
                    if re.match(r'\s*// [a-z][a-z0-9.]*( |$)', x)]
            got = sha([x for x in code if re.match(r'[a-z][a-z0-9.]*( [a-z0-9(),.-]+)?$', x)])
            want = left.pop(name)
            if '--print-sha' in sys.argv:
                print(name, got)
            elif got != want:
                fail(f'sub_{name}\'s instructions have SHA-1 {got}, not {want}')
    if left:
        fail(f'no renut_recomp.*.cpp defines {", ".join(left)}')


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    out, missing, checked = [], 0, False
    for name in COPIES:
        path = os.path.join(gen, 'hot', f'n_{name}.h')
        if not os.path.isfile(path):
            print(f'mp3_patch_pose: no n_{name}.h (no bulk copy): not patched')
            continue
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if MARK in text:
            print(f'mp3_patch_pose: n_{name}.h already patched')
        elif '--check' in sys.argv:
            print(f'mp3_patch_pose: n_{name}.h is NOT patched')
            missing = 1
        else:
            if not checked:
                check_tracks(gen)
                checked = True
            out.append((path, text, patch(name, text)))
    if '--print-sha' in sys.argv:
        return 0
    for path, old, new in out:
        if new != old:
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(new)
            print(f'mp3_patch_pose: {os.path.basename(path)} patched')
    return missing


if __name__ == '__main__':
    sys.exit(main())
