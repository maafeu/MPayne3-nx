#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): three of the mixer's effects left out when there is only silence, in their machine copies.

app/generated/hot/n_<address>.h are tools/localize_native.py's bulk copies (app/generated is the recompiled game and is
not in the repository). This adds lines marked MP3-SILENCE to the fast forms of

  sub_82C29870  a one-channel filter (r3 its object, r4 its two frequencies, r5 the samples, r6 their count)
  sub_82C2A550  six channels side by side to one after the other, in place (r5 the samples, r6 the count a channel)
  sub_82C2A6F8  the way back

as their first statement: mpayne3::silence::OnePole or Interleave (app/src/cpu/hot/mp3_silence.h), which says whether the
call would leave everything as it is. The original statements (o_sub_...) stay as they are. Each function's generated
statements are checked by their SHA-1 first: if a copy is not the one this was written for, nothing is written and the
script fails. Idempotent: a patched copy is left as it is. tools/post_codegen.py runs it.

  python tools/mp3_patch_silence.py [--gen <generated folder>] [--check] [--print-sha]

--check: exit 1 when a copy exists and is not patched (writes nothing).
"""
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-SILENCE'
# 2026-12-18, since the sync with the ultimate base at 14672d47: sub_82C29870's statements changed (was
# 769ce1b434f5ef20623595ee1997c463dc9a358d); sub_82C2A550's and sub_82C2A6F8's did not. The differences: its two calls
# to the copy f_sub_82FAFD90 pass the new rex_card_run argument (the callee shares the caller's card run), and six
# repeated card marks of the same stores went ("REX_CARD(r27 + 132)" after "+ 112", "+ 128" after "+ 120", "+ 140"
# after "+ 136", and three "REX_CARD(l_r11 + 12)" after "+ 4"). The body still starts with REX_CARD_RUN_DECL (no
# rex_uv line), and the call goes right after it, before every other statement: it reads r3-r6 from ctx (no local
# yet), marks nothing and, when it returns, leaves before any card run is open and before any write-back, as before;
# when it does not, the function's own statements run from their start. Nothing it relies on is among the differences.
COPIES = {
    '82C29870': ('995ebc26b920eb7d28b7d67aae1af51a71784de5', 'OnePole(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,'),
    '82C2A550': ('cf11d0e14d6c3a2aaeac41292671e634e14b606e', 'Interleave(base, ctx.r5.u32, ctx.r6.u32,'),
    '82C2A6F8': ('d3e5234ec3ed6cac0a91b6d58269a43529aa508d', 'Interleave(base, ctx.r5.u32, ctx.r6.u32,'),
}
INCLUDE = '#include "cpu/hot/mp3_silence.h"  ' + MARK + ' (tools/mp3_patch_silence.py)\n'
EXTERN = 'REX_EXTERN(__imp__sub_{0});  ' + MARK + '\n'
CALL = ('\tif constexpr (std::is_same_v<S, ::banjo::hot::Fast>) {{  ' + MARK + '\n'
        '\t\tif (::mpayne3::silence::{1} [&] {{ __imp__sub_{0}(ctx, base); }})) return;  ' + MARK + '\n'
        '\t}}  ' + MARK + '\n')
AT = '\tREX_CARD_RUN_DECL\n'


def fail(msg):
    sys.exit(f'mp3_patch_silence: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read app/src/cpu/hot/mp3_silence.h and the new copy, then fix the anchors)')


def body_of(text, name):
    head = f'static void f_sub_{name}(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {{\n'
    if text.count(head) != 1:
        fail(f'the fast form f_sub_{name} is not found once')
    start = text.index(head) + len(head)
    end = text.find('\n}\n', start)
    if end < 0:
        fail(f'the end of f_sub_{name} is not found')
    return start, text[start:end]


def body_sha(body):
    keep = []
    for line in body.splitlines():
        line = line.strip()
        if not line or line.startswith('//') or line.startswith('s.Hit('):
            continue
        keep.append(re.sub(r'\s+', ' ', line))
    return hashlib.sha1('\n'.join(keep).encode()).hexdigest()


def patch(text, name):
    if text.count('#pragma once\n') != 1 or text.count(f'namespace banjo::hot::n_{name} {{\n') != 1:
        fail(f'n_{name}.h has no single "#pragma once" and namespace')
    start, body = body_of(text, name)
    sha = body_sha(body)
    if sha != COPIES[name][0]:
        fail(f"f_sub_{name}'s statements have SHA-1 {sha}, not {COPIES[name][0]}")
    if body.count(AT) != 1:
        fail(f'the first statement of f_sub_{name} is not found once')
    at = start + body.index(AT) + len(AT)
    text = text[:at] + CALL.format(name, COPIES[name][1]) + text[at:]
    space = f'namespace banjo::hot::n_{name} {{\n'
    text = text.replace(space, EXTERN.format(name) + space)
    p = text.find('#pragma once\n') + len('#pragma once\n')
    return text[:p] + INCLUDE + text[p:]


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    out, missing = {}, 0
    for name in COPIES:
        path = os.path.join(gen, 'hot', f'n_{name}.h')
        if not os.path.isfile(path):
            print(f'mp3_patch_silence: no n_{name}.h (no bulk copy): nothing to patch')
            continue
        with open(path, encoding='utf-8', newline='') as f:
            text = f.read()
        if '--print-sha' in sys.argv:
            print(name, body_sha(body_of(text, name)[1]))
        elif MARK in text:
            print(f'mp3_patch_silence: n_{name}.h already patched')
        elif '--check' in sys.argv:
            print(f'mp3_patch_silence: n_{name}.h is NOT patched')
            missing = 1
        else:
            out[path] = patch(text, name)
    for path, text in out.items():
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(text)
        print(f'mp3_patch_silence: {os.path.basename(path)} patched')
    return missing


if __name__ == '__main__':
    sys.exit(main())
