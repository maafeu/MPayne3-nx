#!/usr/bin/env python3
"""MPayne3-nx (2026-12-15): the physics loop's "a step is running" byte, in its machine copy (timing only; the key
mpayne3_draw_through_physics, app/src/mpayne3_draw_through_physics.cpp).

The game's physics loop (sub_82215D58) stores 1 to the byte at 0x83217991 in front of each call of the physics update
(sub_82F0A238, through a vtable) and 0 after it. Two places read that byte (every lbz of 31121 off 0x83210000 in the
recompiled code):

  - sub_82496940, the D3D thread's player, before EVERY command of its list: while the byte is set it yields
    (sub_82C65A30(-2)) and looks again, so the list stands still for the whole step;
  - sub_8298B108, once at its start: one yield when the byte is set, and then it runs on, set or not.

The main thread stores the byte and goes straight on: it does not wait for the player to stop, so a command under way
runs on into the step, and the second reader works right through it. The byte is a courtesy to a console whose D3D
thread shared a core with a physics worker, not a lock on anything. Here the player's yields turn into sleeps of
0.1-0.16 ms (the SDK's yield back-off): 1.7-2.8 ms of the D3D thread's frame in the marina, s_nyc2 and the nightclub
(run SP3's profiles).

The patch: the stored 1 is ANDed with mpayne3::physics::g_step_flag, 1 unless the key is on. No new function and no new
branch, and two lines changed in place (none added), so the function keeps its trained profile (pgo-inplace) and so do
the ones after it in its shard (an override through banjo::hot::TryCustomOverride would add a function to every shard's prelude and shift their profile numbers).
The original statements (o_sub_82215D58) stay as they are.

The store's surroundings are checked first (the two stores of the byte and the indirect call between them): if the copy
is not the one this was written for, nothing is written and the script fails. Idempotent. tools/post_codegen.py runs it
after the copies are written.

  python tools/mp3_patch_physics_flag.py [--gen <generated folder>] [--check]

--check: exit 1 when the copy exists and is not patched (writes nothing).
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = '// MP3-PATCH'
NAME = 'n_82215D58.h'
SPACE = 'namespace banjo::hot::n_82215D58 {\n'
DECL = ('namespace mpayne3::physics { extern uint8_t g_step_flag; } namespace banjo::hot::n_82215D58 {  ' + MARK +
        ' (tools/mp3_patch_physics_flag.py)\n')
F_HEAD = 'static void f_sub_82215D58(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {\n'
STORE = '\tBANJO_HOT_STORE_D_U8_C(r28.u32, 31121, l_r11.u8);\n'
NEW = ('\tBANJO_HOT_STORE_D_U8_C(r28.u32, 31121, uint8_t(l_r11.u8 & ::mpayne3::physics::g_step_flag));  ' + MARK + '\n')
BEFORE = ('\tl_r11.s64 = 1;\n\tl_r3.u64 = REX_LOAD_D_U32(r29.u32, 31080);\n\tl_f1.f64 = f31.f64;\n')
CALL = 'REX_CALL_INDIRECT_FUNC_AT(0x82215D58, 1, ctr.u32);'
AFTER = '\tl_r11.s64 = 0;\n\tl_r3.u64 = r27.u64;\n'


def fail(msg):
    sys.exit(f'mp3_patch_physics_flag: {msg}; the copy is not the one this patch was written for: nothing written '
             f'(read this tool\'s header and the new copy, then fix the anchors)')


def patch(text):
    if text.count(SPACE) != 1:
        fail('the copy\'s namespace does not open once')
    start = text.find(F_HEAD)
    if start < 0 or text.count(F_HEAD) != 1:
        fail('the fast form f_sub_82215D58 is not found once')
    end = text.find('\n}\n', start)
    body = text[start:end]
    if body.count(STORE) != 2:
        fail(f'the byte is stored {body.count(STORE)} times, not twice')
    first = body.index(STORE)
    second = body.index(STORE, first + 1)
    if not body[:first].endswith(BEFORE):
        fail('the first store does not follow "li r11,1" and the loads of the call')
    if CALL not in body[first:second] or not body[:second].endswith(AFTER):
        fail('the update\'s indirect call is not between the two stores')
    at = start + first
    out = text[:at] + NEW + text[at + len(STORE):]
    return out.replace(SPACE, DECL)


def main():
    gen = sys.argv[sys.argv.index('--gen') + 1] if '--gen' in sys.argv else os.path.join(ROOT, 'app', 'generated')
    path = os.path.join(gen, 'hot', NAME)
    if not os.path.isfile(path):
        print(f'mp3_patch_physics_flag: no app/generated/hot/{NAME} (sub_82215D58 has no bulk copy): nothing to patch; '
              'mpayne3_draw_through_physics does nothing')
        return 0
    with open(path, encoding='utf-8', newline='') as f:
        text = f.read()
    if MARK in text:
        print(f'mp3_patch_physics_flag: {NAME} already patched')
        return 0
    if '--check' in sys.argv:
        print(f'mp3_patch_physics_flag: {NAME} is NOT patched')
        return 1
    out = patch(text)
    with open(path, 'w', encoding='utf-8', newline='') as f:
        f.write(out)
    print(f'mp3_patch_physics_flag: {NAME} patched (the step flag\'s first store)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
