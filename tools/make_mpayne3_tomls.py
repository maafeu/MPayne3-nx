#!/usr/bin/env python3
"""MPayne3-nx (2026-12-03): the Switch package's tomls for Max Payne 3, made from the base's (Beautiful Katamari's)
dist/switch/katamari-nx (renut.toml, renut_play.toml, renut_ab.toml and configs/) into dist/switch/MPayne3:

  - the SD paths move to sdmc:/switch/MPayne3 (the folder the console session writes to);
  - Katamari's own keys (katamari_*: its hand-written matrix copies, its DLC packs) are dropped: Max Payne 3's build
    defines none of them;
  - the header names this game and the credits; the title update 3 paragraph (Katamari's update files) is dropped.

Every other key stays as the base ships it (no key in renut.toml changes the picture from the base's defaults).
renut_ab.toml keeps the base's A/B layout: 30 s halves, the do-nothing control target.

The package's default (the user's decisions: handheld 30 on 2026-12-10, docked's range on 12-13, docked an even 30 on
12-22) is DEFAULT_KEYS: it goes into the NRO's fixed settings (app/mpayne3_switch_defaults.toml) and into
renut_default.toml, the package's mpayne3.toml. Every other toml here sets those keys itself (set_explicit), so each
keeps its meaning over the fixed settings.

  python -P tools/make_mpayne3_tomls.py
"""
import os
import re
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'dist', 'switch', 'katamari-nx')
DST = os.path.join(ROOT, 'dist', 'switch', 'MPayne3')

HEADER = {
    'renut.toml': 'the built-in settings with logs, profiler and diagnostics on (720 lines handheld, 1080 docked)',
    'renut_play.toml': 'renut.toml with the render-thread diagnostics off, for playing',
    'renut_ab.toml': 'the console A/B settings (30 s halves, a do-nothing control target in the same session)',
}
CREDITS = ("# Made by tools/make_mpayne3_tomls.py from the ultimate base's Switch tomls (renut_nx_ultimate_base, Beautiful\n"
           "# Katamari's). Copy it next to MPayne3.nro as renut.toml. Credits: reNut's renderer (masterspike52, reuse\n"
           "# permitted), the ultimate base and its ports (docs/ultimate-fixes.md), renut-nx, banjo-nx, sa2-nx, NetherSX2_nx\n"
           "# (four-core layout), battd_nx (the GPU arena), bejeweled3-nx and the zuma ports (hot functions). GPL-3.0.\n")


def convert(text, name):
    lines = text.splitlines(keepends=True)
    out = []
    # The base's first lines: its own header (up to the first non-comment line or the base's 'banjo-nx test config').
    i = 0
    while i < len(lines) and lines[i].startswith('#') and 'test config' not in lines[i]:
        i += 1
    what = HEADER.get(name, f'{name}, a variant of renut.toml')
    out.append(f'# MPayne3-nx (Max Payne 3 on the Switch, Renut\'s renderer on deko3d): {what}\n')
    out.append(CREDITS)
    skip_tu3 = False
    for line in lines[i:]:
        if line.startswith('# Title update 3 (2026-10-29): banjo-nx is now the updated game'):
            skip_tu3 = True
        if skip_tu3:
            if line.startswith('#'):
                continue
            skip_tu3 = False
        if re.match(r'\s*katamari_\w+\s*=', line):
            continue
        line = line.replace('sdmc:/switch/katamari-nx', 'sdmc:/switch/MPayne3')
        line = line.replace('katamari-nx.nro', 'MPayne3.nro').replace('katamari.toml', 'renut.toml')
        # Pixel-identical by default (the user's rule): SMAA off and the Xbox 360's 720 lines docked too. The base had
        # both on (Katamari's user's choices); here they are configs/renut_smaa.toml and renut_1080_docked.toml.
        if name not in PICTURE_VARIANTS:
            line = re.sub(r'^banjo_renut_smaa = true', 'banjo_renut_smaa = false', line)
            line = re.sub(r'^banjo_renut_render_height_docked = 1080', 'banjo_renut_render_height_docked = 720', line)
            # the HUD and menus at 720 lines docked too (the base drew them at 1080 over a scaled-up 3D image)
            line = re.sub(r'^banjo_renut_display_height_docked = 1080', 'banjo_renut_display_height_docked = 720', line)
        out.append(line)
    text = ''.join(out)
    # MPayne3-nx (2026-12-03): base keys this game needs on (docs/off-by-default.md: "The game that needs it sets it in
    # its own toml, after checking its own picture"), in every toml.
    for key, (value, why) in {**GAME_KEYS, **PORT_KEYS}.items():
        text = set_top_level(text, key, value, why)
    text = set_explicit(text)
    # MPayne3-nx (2026-12-05, runs PKG378 / NS_off1 / NS_on2 / NS_off2): the config for playing leaves the SDK's stack
    # sampler off. It pauses a busy game thread 1,000 times a second from above every game thread: in the hotel at a
    # fixed 378, 0.35 fps (0.7 %) on the mixer-load line in both pairs, and 2-5 points more frames of 20 ms or more.
    # Timing only; rex_profile.log keeps every thread's CPU (log_level), without the code addresses.
    if name == 'renut_play.toml':
        text, n = re.subn(r'(?m)^switch_profile_stacks = true$',
                          '# MPayne3-nx (2026-12-05): off for playing: the sampler costs about 0.7 % of the frame '
                          '(runs NS_*,\n# docs/MPayne3-notes.md). The other configs keep it on for profiles.\n'
                          'switch_profile_stacks = false', text)
        assert n == 1, 'renut_play.toml: no switch_profile_stacks = true line'
    return text


def set_top_level(text, key, value, why):
    """key = value at the top level of a toml: replaced where it stands before the first table header, else written
    just above that header (above the header's own comment lines). MPayne3-nx (2026-12-03, 09:36): these keys were
    first appended at the end, after the base's [input_p1] / [input_p2] tables, where TOML puts them inside
    [input_p2]; the SDK's loader (sdk/src/core/cvar.cpp, ApplyTomlTable) reads a table's keys as <table>_<key>, so
    they were input_p2_sasrt_renut_depth_restore and the like, and no setting of that name exists."""
    lines = text.splitlines(keepends=True)
    first = next((i for i, l in enumerate(lines) if re.match(r'\s*\[', l)), len(lines))
    for i in range(first):
        if re.match(rf'{re.escape(key)}\s*=', lines[i]):
            lines[i] = f'{key} = {value}\n'
            return ''.join(lines)
    at = first
    while at > 0 and lines[at - 1].startswith('#'):
        at -= 1
    block = f'# MPayne3-nx: {why}\n{key} = {value}\n\n'
    if at > 0 and lines[at - 1].strip():
        block = '\n' + block
    lines.insert(at, block)
    return ''.join(lines)


def set_top_level_block(text, keys, why):
    """As set_top_level for each of 'keys' (a dict): replaced where it stands, the missing ones written together under
    one comment (set_top_level's place: above the first table header and its comment lines)."""
    lines = text.splitlines(keepends=True)
    first = next((i for i, l in enumerate(lines) if re.match(r'\s*\[', l)), len(lines))
    missing = {}
    for key, value in keys.items():
        for i in range(first):
            if re.match(rf'{re.escape(key)}\s*=', lines[i]):
                lines[i] = f'{key} = {value}\n'
                break
        else:
            missing[key] = value
    if missing:
        at = first
        while at > 0 and lines[at - 1].startswith('#'):
            at -= 1
        block = f'# MPayne3-nx: {why}\n' + ''.join(f'{k} = {v}\n' for k, v in missing.items()) + '\n'
        if at > 0 and lines[at - 1].strip():
            block = ('\n' if lines[at - 1].endswith('\n') else '\n\n') + block
        lines.insert(at, block)
    return ''.join(lines)


def top_level_value(text, key):
    """The value text of 'key = value' at the top level (before the first table header), or None."""
    for line in text.splitlines():
        if re.match(r'\s*\[', line):
            return None
        m = re.match(rf'{re.escape(key)}\s*=\s*(\S+)', line)
        if m:
            return m.group(1)
    return None


def set_explicit(text):
    """MPayne3-nx (2026-12-10): each key of the package default (DEFAULT_KEYS) that this toml does not set, written in
    at the value it had before the default went into the NRO's fixed settings (EXPLICIT_KEYS; the two dynamic switches
    as the toml's own banjo_renut_dynamic_resolution, else off as the old fixed settings had it). Keys the toml sets are
    left as they are."""
    keys = {k: v for k, v in EXPLICIT_KEYS.items() if top_level_value(text, k) is None}
    legacy = top_level_value(text, 'banjo_renut_dynamic_resolution') or 'false'
    keys.update({k: legacy for k in DYNAMIC_SWITCHES if top_level_value(text, k) is None})
    if not keys:
        return text
    return set_top_level_block(text, keys, 'the package default\'s keys (configs/renut_default.toml, the NRO\'s fixed\n'
                                           '# settings since 2026-12-10) at the values this toml had before them, so that\n'
                                           '# it keeps its meaning over those fixed settings (tools/make_mpayne3_tomls.py).')


# MPayne3-nx (2026-12-03): the base's keys that are off by default and that Max Payne 3's picture needs on.
GAME_KEYS = {
    'sasrt_renut_depth_restore': ('true', 'the EDRAM depth restore. After each predicated tile is resolved (and its\n'
                                  '# depth cleared), the game draws the resolved depth words as colour into the EDRAM\n'
                                  '# of its depth surface (4006D450 over 4006C900, base 0, pitch 1280) and binds the\n'
                                  '# depth again: on the console the words are the depth. Off, the gameplay lighting\n'
                                  '# finds a cleared depth (a black or foggy frame). docs/MPayne3-notes.md,\n'
                                  '# "Gameplay lighting".'),
    'renut_restore_stencil': ('true', 'the restore also takes the stencil from the words (the sun light tests\n'
                              '# stencil bit 0: without it no pixel is lit by it).'),
    'thread_semaphore_address_wait': ('true', 'a thread blocked on a guest semaphore sleeps on an address and a release\n'
                                      '# hands it its unit (port 148, blur-nx\'s audit #10), so the woken thread takes no\n'
                                      '# host mutex before it runs: the main thread no longer waits in NtReleaseSemaphore\n'
                                      '# behind a woken job worker that has no core yet (4.7 % of it -> 0). Timing only (the\n'
                                      '# 360\'s semaphore semantics). Console runs SA_ctl / SA_new / SA_ctl2 (one NRO, one\n'
                                      '# session): 48.68 / 50.98 / 48.58 fps at 360 docked. docs/MPayne3-notes.md, "The\n'
                                      '# frame\'s wait chain".'),
    'banjo_renut_smaa_after_ps': ('"8D42760B0383C0D8"','Max Payne 3\'s final composite (the full-screen pass the HUD is\n'
                                  '# drawn over; run K\'s frame diagnostic). The base draws the 3D at a render height\n'
                                  '# below the display\'s, and SMAA, only on frames that draw the composite named here (its\n'
                                  '# default is Banjo\'s, which this game never draws: run M\'s 540 lines were not applied).\n'
                                  '# At the default height (720 lines, the display\'s) nothing changes: no upscale pass is\n'
                                  '# drawn. docs/MPayne3-notes.md, "Run O".'),
    # MPayne3-nx (2026-12-19): base port 626's level readback off (docs/ultimate-sync.md, section 13).
    'nier_resolve_level_readback': ('false', 'base port 626\'s level readback off. It copies a small colour resolve\n'
                                    '# at any level back into guest memory when the host\'s frame is done, a frame or more\n'
                                    '# after the game\'s Resolve call, at the address worked out from the texture\'s\n'
                                    '# header as guest memory holds it then. Since the sync, at the first 3D frame after a\n'
                                    '# checkpoint load, the game restarted itself in about half of the runs: RAGE\'s\n'
                                    '# resource fixup met a pointer "neither virtual nor physical" and called its fatal\n'
                                    '# error, which relaunches the title. Off: no restart in runs NO11; the build before\n'
                                    '# the sync, without the readback: none in run PR1. The picture is that build\'s.\n'
                                    '# docs/ultimate-sync.md, section 13.'),
}

# MPayne3-nx (2026-12-03): this port's own keys that are exact (the same pixels) and that the console showed faster, on
# in every toml. Each one's checks are in docs/MPayne3-notes.md.
PORT_KEYS = {
    'mpayne3_restore_lazy': ('true', 'the depth restore drawn at the first draw that uses the depth (a resolve, or a\n'
                             '# clear that leaves part of it), not at every bind: half the restores were never read.\n'
                             '# The same pixels (a same-run A/B on the PC, run I\'s console shots); console run I:\n'
                             '# 54.1 -> 47.0 ms GPU a frame, 18.4 -> 21.1 fps. docs/MPayne3-notes.md, "The lazy\n'
                             '# restore".'),
    'mpayne3_restore_stencil_adaptive': ('true', 'the restore draws only the stencil passes that change a pixel\n'
                                         '# (with the next key: decided by one compute dispatch over the words).'),
    'mpayne3_restore_summary_compute': ('true', 'the adaptive restore\'s summary in one compute dispatch (without it\n'
                                        '# the adaptive key is slower than the eight passes: run H). The same pixels (a\n'
                                        '# same-run A/B on the PC, run J\'s console shots); console run J: 46.9 -> 42.2 ms\n'
                                        '# GPU a frame, 21.1 -> 23.5 fps. docs/MPayne3-notes.md, "Run J".'),
    'sasrt_gpu_tiled_cache': ('true', 'Maxwell\'s tiled caching (binning; the base leaves it off, game by game).\n'
                              '# Same pixels by the hardware\'s design (run L\'s console shots across both halves);\n'
                              '# console run L: 23.6 -> 25.7 fps, GPU 42.0 -> 38.5 ms a frame. docs/MPayne3-notes.md,\n'
                              '# "Run L".'),
    'mpayne3_native_constant_fn': ('true', 'the game\'s D3D constant setters (SetVertex/PixelShaderConstantFN) done\n'
                                   '# natively: the same bytes, mask and store cards. The same pixels (run Q\'s console\n'
                                   '# shots across both halves of its A/B); console run Q: 0.4 ms less CPU a frame in\n'
                                   '# every pair. docs/MPayne3-notes.md, "Run Q".'),
    'mpayne3_null_texture_marks': ('true', 'D3D\'s SetTexture with a NULL texture marked for the capture\'s marked compare\n'
                                   '# (without it the compare turned itself off in every run at that unmarked change;\n'
                                   '# with it and the viewport\'s chunk, verify run W found no miss). Exact; console runs\n'
                                   '# X / Y (one NRO): 30.96 against 30.59 fps, game thread CPU 31.4 against 32.3 ms.\n'
                                   '# docs/MPayne3-notes.md, "Runs X and Y".'),
    'mpayne3_tile_resolve_merge': ('true', 'the G-buffer\'s two predicated tiles resolved (and cleared after) once over\n'
                                   '# both rects instead of once a tile: whole, the colour resolves are left in the\n'
                                   '# targets\' images. The same pixels (a same-run A/B on the PC, run TR\'s console shots\n'
                                   '# across both halves); console run TR: GPU 29.14 -> 28.14 ms a frame in every pair.\n'
                                   '# docs/MPayne3-notes.md, "Run TR".'),
    'mpayne3_restore_stencil_by_depth': ('true', 'when the lighting restore\'s words hold stencil 0x7F where their\n'
                                         '# depth bits are 0 and 0xFF elsewhere (checked by the GPU at every restore),\n'
                                         '# the stencil comes from the depth pass and one depth-tested pass instead of\n'
                                         '# a one-bit pass reading every word. The same pixels (PC A/B bydepth2_ab, run\n'
                                         '# BD2_ab\'s console shots across both halves); console run BD2_ab: GPU 38.85 ->\n'
                                         '# 37.99 ms a frame at 720 in every pair. docs/MPayne3-notes.md, "Run BD2_ab".'),
    # MPayne3-nx (2026-12-10, the user: "work towards the four core mode"): not a picture key (the threads' cores).
    'banjo_forwarder_program_id': ('"05AC36FA568D3000"', 'the program id of a Sphaira forwarder of\n'
                                   '# sdmc:/switch/MPayne3/MPayne3.nro (the first 8 bytes of SHA-256 of that path written\n'
                                   '# twice, as the SDK\'s SphairaForwarderOfThisNro works it out). Started from that\n'
                                   '# forwarder (or a Sphaira forwarder of the NRO at another path: any non-empty id lets\n'
                                   '# the check run), the NRO writes the forwarder\'s four-core NPDM and the next launch\n'
                                   '# has CPU 0-3 (four_core_mode, on by default). Empty (the fixed settings until now)\n'
                                   '# turned the NPDM off before that check; the tomls named Katamari\'s forwarder.\n'
                                   '# Console runs FH_4 / FH_ctl (the held hotel frame, the forwarder\'s clocks): 36.95\n'
                                   '# fps on four cores against 36.36 on three. docs/MPayne3-notes.md, "Four-core mode\n'
                                   '# on the console".'),
    # MPayne3-nx (2026-12-10, the user: "Make the best decisions to achieve the 50 fps target"): not a picture key.
    'banjo_system_core': ('2', 'with four cores granted (started from the forwarder above), the base\'s layout (the\n'
                          '# audio output, the Audio Worker and the renderer\'s command stage on core 3, above the\n'
                          '# game\'s threads there) and the game\'s own threads allowed on core 3 too (1: kept on\n'
                          '# cores 0-2, which left about 40 % of core 3 idle; 0: core 3 left to the system). No\n'
                          '# effect with the three cores of an hbmenu launch (the mode is 0 there). Timing only.\n'
                          '# Console runs at the forwarder\'s clocks, handheld 360: the held hotel frame FH_m2 39.50\n'
                          '# fps against 36.95 (FH_4, 1) and 36.36 (FH_ctl, three cores); moving play FCH4_m2 29.75\n'
                          '# fps in its heavy windows against 27.41 (FCH4, 1, the same path), fewer audio requests\n'
                          '# without data (124 against 639). docs/MPayne3-notes.md, "Four-core mode on the console".'),
    # MPayne3-nx (2026-12-15): not a picture key, and the same sound.
    'banjo_xma_frame_cache': ('true', 'a sound frame decoded before is answered from memory: with 24 MB 69-87 %\n'
                              '# of the frames in the later chapters, and the decoder\'s thread from 20.0 to 9.75 % of a\n'
                              '# core (run R17). banjo_xma_frame_cache_verify compares the answers with FFmpeg\'s decode:\n'
                              '# 0 differ. docs/MPayne3-notes.md, "The sound decoder".'),
    # MPayne3-nx (2026-12-16): the same sound, 104 MB more of the heap (at least 455 MB of it stayed free in 289 runs).
    'banjo_xma_frame_cache_mb': ('128', 'MB of decoded sound frames kept (the SDK\'s default: 24, which threw one\n'
                                 '# frame out for every one decoded in the later chapters). 77-94 % of the frames answered\n'
                                 '# in s_nyc2 against 58-78 %, the decoder\'s thread 10.4-11.7 -> 8.2 % of a core, the\n'
                                 '# nightclub 10.5 -> 9.1, the boat 10.2 -> 8.9 (runs R37, R38); 256 MB gave no more.'),
    # MPayne3-nx (2026-12-16): timing only (sdk/src/kernel/xboxkrnl/critsec_barge.h).
    'kernel_critsec_barge': ('true', 'a guest critical section is free as soon as its owner leaves, not handed to a\n'
                             '# sleeper that still needs a core. The real nightclub (runs R41-R44): the main thread waits\n'
                             '# 0.4 % of its time for one, not 8 %, the animation workers 9 %, not 17; at equal draws\n'
                             '# -0.8 ms a frame (0.56), in the heaviest windows -2.0 (0.39).'),
    # MPayne3-nx (2026-12-12, the user: "make sensible decisions"): not a picture key (a thread's priority).
    'switch_thread_priorities': ('"Main XThread=0x3A"', 'the game\'s main thread one step above the other game\n'
                                 '# threads and the audio mixer (0x3A against 0x3B; Renut\'s render thread 0x2C and the\n'
                                 '# audio threads 0x2A-0x2D stay above it): with four cores a ready main thread takes a\n'
                                 '# core from the mixer or a job worker instead of waiting out its time slice; the\n'
                                 '# mixer runs on the other cores. Timing only. Console runs TP_hh and TP_hh2\n'
                                 '# (handheld 360 uncapped, the fights, in-run A/B target 991): -1.09 and -0.90 ms a\n'
                                 '# frame at equal draws (-0.99, standard error 0.27), no audio request without data\n'
                                 '# in any raised half. (2026-12-04, three cores: the main thread and the job workers\n'
                                 '# raised together starved the mixer, run TPAB.) docs/MPayne3-notes.md, "Runs TP_hh".'),
}


# The picture options, each one key (or one pair) away from renut.toml, for the user to decide on.
PICTURE_VARIANTS = {
    'renut_smaa.toml': ('SMAA on (smooths edges: not the game\'s own picture)', {'banjo_renut_smaa': 'true'}),
    'renut_1080_docked.toml': ('1080 lines docked, the 3D image and the HUD (sharper than the Xbox 360\'s 720: not the '
                               'game\'s own picture)',
                               {'banjo_renut_render_height_docked': '1080', 'banjo_renut_display_height_docked': '1080'}),
    'renut_576_docked.toml': ('the 3D image at 576 lines docked (1024x576, scaled up to 720 by one bilinear pass), the '
                              'HUD and text at 720 (softer than the game\'s 720: not the game\'s own picture; console '
                              'run P: 31.2 fps against 25.7 at 720 in the hotel, docs/MPayne3-notes.md "Run P")',
                              {'banjo_renut_render_height_docked': '576'}),
}


# MPayne3-nx (2026-12-10, handheld from today): one setup for both modes, with the handheld keys of commit c8102294
# (taken at the next frame after docking or undocking). Docked: a fixed 378 with the game's limiter at 60 (as
# configs/renut_378_60fps.toml: 50.9 fps in the hotel). Handheld: an even 30 with the 3D by the GPU's time between 396
# and 504 lines (a fixed 468 missed 30 at the shootdodge prompt, run HH_move468; runs HH_dyn and HH_dyn2 held 29.99 at
# 504 with short steps to 468). The CPU side is left out of the budget: under the 30 lock the game's frame is 33 ms,
# which would raise it past the display's 33.3. Picture options (the 3D below the game's 720 in both modes, the HUD at
# 720).
# The user's decision (2026-12-10, "Yes, make it default"): this is the package's default. The NRO's fixed settings
# (app/mpayne3_switch_defaults.toml: what a player gets with the short mpayne3.toml the game writes at its first start,
# as the web installer leaves it) carry these keys, and the package's mpayne3.toml is renut_default.toml
# (renut_play.toml with these keys). renut.toml and every other toml here keep their own meaning: each one sets every
# key below itself (EXPLICIT_KEYS), since the fixed settings come first and the SD card's toml after.
# Each mode's own dynamic switch (banjo_renut_dynamic_resolution_handheld / _docked) in place of HH_dyn's
# banjo_renut_dynamic_resolution = true with docked 378 to 378: the same handheld range; docked the fixed height of
# run PKG378's renut_378_60fps.toml. The game menu's rows then show it (the docked row's 672x378 and both switches,
# app/src/game_menu.cpp), and a docked height chosen there is used.
# MPayne3-nx (2026-12-13, the user: "Yes, make it default", after runs DY_dk2 / DY_dk4): docked, the 3D at 378 to 432
# lines by the GPU's time (steps 378 396 414 432 on an 18-line grid; lower above 19.5 ms a frame, docked's own budget
# banjo_renut_dynamic_gpu_ms_docked): 432 for 54-88 % of the fights' play (all the moving play) at about 0.15 ms a frame
# at equal draws, the GPU-heavy hotel at 378. The fixed 378 stays the docked height when the game menu's docked
# dynamic row is turned off. The setup before it (docked a fixed 378) is configs/renut_378_docked_handheld30.toml.
OLD_DEFAULT_KEYS = {
    'banjo_renut_render_height_docked': '378', 'mpayne3_frame_lock': '1',
    'banjo_renut_dynamic_resolution_handheld': 'true', 'banjo_renut_dynamic_resolution_docked': 'false',
    'banjo_renut_dynamic_handheld_low': '396', 'banjo_renut_dynamic_handheld_high': '504',
    'banjo_renut_dynamic_steps': '2', 'sasrt_dynamic_lines_handheld': '36', 'banjo_renut_dynamic_gpu_ms': '32.5',
    'sasrt_dynamic_cpu_aware': 'false', 'sasrt_dynamic_up_room_ms': '0.5', 'mpayne3_frame_lock_handheld': '2',
    'mpayne3_swap_interval_handheld': '2'}
OLD_DEFAULT_WHAT = ('the 3D image at 378 lines docked with the game\'s frame limiter at 60 (as configs/renut_378_60fps.toml: '
                    '50.9 fps in the hotel), and handheld an even 30 (mpayne3_frame_lock_handheld = 2, '
                    'mpayne3_swap_interval_handheld = 2) with the 3D at 396 to 504 lines by the GPU\'s time (lower above '
                    '32.5 ms a frame; scaled up to 720 by one bilinear pass; the HUD and text at 720: not the game\'s own '
                    'picture): runs HH_dyn and HH_dyn2 held 29.99 fps in moving play, at 504 lines most of the time (the '
                    'package default from 2026-12-10 to 12-13)')
# The default from 2026-12-13 to 12-22 (docked uncapped by the GPU's time, the game's limiter at 60), an option since.
UNCAPPED_KEYS = {
    **OLD_DEFAULT_KEYS, 'banjo_renut_dynamic_resolution_docked': 'true',
    'banjo_renut_dynamic_docked_low': '378', 'banjo_renut_dynamic_docked_high': '432',
    'sasrt_dynamic_lines_docked': '18', 'banjo_renut_dynamic_gpu_ms_docked': '19.5'}
UNCAPPED_WHAT = ('the 3D image docked at 378 to 432 lines by the GPU\'s time (lower above 19.5 ms a frame) with the '
                 'game\'s frame limiter at 60, and handheld an even 30 (mpayne3_frame_lock_handheld = 2, '
                 'mpayne3_swap_interval_handheld = 2) with the 3D at 396 to 504 lines by the GPU\'s time (lower above '
                 '32.5 ms a frame); both scaled up to 720 by one bilinear pass, the HUD and text at 720: not the game\'s '
                 'own picture. Docked as fast as the game goes, not even: run MT1, the 18-level tour at memory 1862.4 '
                 'MHz, 49.0 fps on average, 53 % of 10 s windows at 50 or more, the nightclub\'s start under 30 (the '
                 'package default from 2026-12-13 to 12-22). Copy it over mpayne3.toml')
UNCAPPED_FILE = 'renut_docked_uncapped.toml'
# MPayne3-nx (2026-12-22, the user: "Make it default", after runs D30A-D30T): docked an even 30 with a sharper 3D image,
# configs/renut_default_30_docked.toml until now. The game's limiter at 30 and each image held for two refreshes of the
# 60 Hz display (banjo_deko3d_swap_interval; handheld has its own, mpayne3_swap_interval_handheld), the docked range 540
# to 720 lines against a 32.5 ms budget on a 36-line grid with four heights between the ends (540 576 612 648 684 720;
# handheld's 396-504 keeps its four heights), and 1 s since the last change before a lower docked height
# (banjo_renut_dynamic_down_s; handheld keeps mpayne3_dynamic_down_s_handheld's 5 s). Run D30T, the 18-level tour: 458
# of 471 windows of 10 s at 29.5 fps or more (97 %), 12 levels without a miss; the misses the nightclub's start (main
# thread bound) and five single dips.
DEFAULT_KEYS = {
    **UNCAPPED_KEYS, 'mpayne3_frame_lock': '2',
    'banjo_renut_dynamic_docked_low': '540', 'banjo_renut_dynamic_docked_high': '720',
    'sasrt_dynamic_lines_docked': '36', 'banjo_renut_dynamic_gpu_ms_docked': '32.5', 'banjo_renut_dynamic_steps': '4',
    'banjo_deko3d_swap_interval': '2', 'banjo_renut_dynamic_down_s': '1.0'}
DEFAULT_WHAT = ('an even 30 in both modes. Docked: the game\'s frame limiter at 30 (mpayne3_frame_lock = 2), each image '
                'held for two refreshes (banjo_deko3d_swap_interval = 2), the 3D image at 540 to 720 lines by the GPU\'s '
                'time (lower above 32.5 ms a frame, 1 s after the last change; at 720, the display\'s own size, no '
                'upscale). Handheld: mpayne3_frame_lock_handheld = 2, mpayne3_swap_interval_handheld = 2, the 3D at 396 '
                'to 504 lines by the GPU\'s time (lower above 32.5 ms a frame). Scaled up to 720 by one bilinear pass '
                'below 720, the HUD and text at 720: not the game\'s own picture. Run D30T, the 18-level docked tour: 458 '
                'of 471 windows of 10 s at 29.5 fps or more (97 %); runs HH_dyn and HH_dyn2 held 29.99 fps in handheld '
                'moving play')
DEFAULT_FILE = 'renut_default.toml'
# The value each toml made here had for DEFAULT_KEYS before they went into the fixed settings: the old fixed settings'
# (720 lines docked, the dynamic range 540 to 720 in 4 steps at 34.5 ms) or, for the keys they did not set, the code's
# default. Written into every toml that does not set the key itself. The two dynamic switches follow the toml's own
# banjo_renut_dynamic_resolution (as the code's DynamicLegacyOnce did when neither switch was set anywhere).
EXPLICIT_KEYS = {
    'banjo_renut_render_height_docked': '720', 'mpayne3_frame_lock': '-1',
    'banjo_renut_dynamic_handheld_low': '540', 'banjo_renut_dynamic_handheld_high': '720',
    'banjo_renut_dynamic_steps': '4', 'sasrt_dynamic_lines_handheld': '36', 'banjo_renut_dynamic_gpu_ms': '34.5',
    'sasrt_dynamic_cpu_aware': 'true', 'sasrt_dynamic_up_room_ms': '1.0', 'mpayne3_frame_lock_handheld': '-2',
    'mpayne3_swap_interval_handheld': '0',
    # 2026-12-13: the docked range's keys (the old fixed settings' 720 to 1080, the code's 36-line grid, no budget of
    # its own)
    'banjo_renut_dynamic_docked_low': '720', 'banjo_renut_dynamic_docked_high': '1080',
    'sasrt_dynamic_lines_docked': '36', 'banjo_renut_dynamic_gpu_ms_docked': '0',
    # 2026-12-22: the docked even 30's two keys at the code's defaults (one refresh an image, 5 s before a lower height)
    'banjo_deko3d_swap_interval': '1', 'banjo_renut_dynamic_down_s': '5.0'}
DYNAMIC_SWITCHES = ('banjo_renut_dynamic_resolution_handheld', 'banjo_renut_dynamic_resolution_docked')
assert set(EXPLICIT_KEYS) | set(DYNAMIC_SWITCHES) == set(DEFAULT_KEYS)


# MPayne3-nx (2026-12-03): timing options, this port's own keys (not in renut.toml: appended at the end).
TIMING_VARIANTS = {
    'renut_60fps.toml': ('the game\'s frame limiter at 60 fps (mpayne3_frame_lock = 1: up to twice the frames of the '
                         'game\'s own 30; timing only, each frame drawn as before; app/src/mpayne3_frame_lock.cpp)',
                         {'mpayne3_frame_lock': '1'}),
    # MPayne3-nx (2026-12-04, the user: "Yes, locked 30"): an even 30, each image held for two refreshes of the 60 Hz
    # display (the base's banjo_deko3d_swap_interval, kInitOnly). Timing only. Not the default while the hotel's frame
    # at 720 docked needs more than 33.3 ms of GPU (run V30_720: 37.2 ms; a frame over 33.3 ms is then held for three
    # refreshes). The second also draws the 3D at 576 (a picture option: the user's decision).
    'renut_30fps.toml': ('each image held for two refreshes of the 60 Hz display (banjo_deko3d_swap_interval = 2): an '
                         'even 30 when a frame fits in 33.3 ms, as the Xbox 360 paces it (timing only, each frame drawn '
                         'as before; at 720 docked the hotel needs 37 ms of GPU today, so its frames come every 2 or 3 '
                         'refreshes: docs/MPayne3-notes.md, "The target: a locked 30")',
                         {'banjo_deko3d_swap_interval': '2'}),
    'renut_576_30fps.toml': ('the 3D image at 576 lines docked (as configs/renut_576_docked.toml: not the game\'s own '
                             'picture) and each image held for two refreshes (banjo_deko3d_swap_interval = 2): an even 30 '
                             'docked in the hotel (GPU about 28 ms a frame at 576, run TR)',
                             {'banjo_renut_render_height_docked': '576', 'banjo_deko3d_swap_interval': '2'}),
    # MPayne3-nx (2026-12-05, the target since 12-04 06:00: above 50 fps docked): the two heights that hold it in the
    # hotel, uncapped. Picture options (the 3D below the game's 720, the HUD at 720): the user's decision.
    'renut_360_60fps.toml': ('the 3D image at 360 lines docked (640x360, scaled up to 720 by one bilinear pass; the HUD '
                             'and text at 720: not the game\'s own picture) and the game\'s frame limiter at 60 '
                             '(mpayne3_frame_lock = 1): 51.5 fps docked in the hotel (run DYN_360_432), 33-44 in '
                             'moving play, where the three cores are full (docs/MPayne3-notes.md, "Run DYN_360_432")',
                             {'banjo_renut_render_height_docked': '360', 'mpayne3_frame_lock': '1'}),
    'renut_378_60fps.toml': ('the 3D image at 378 lines docked (672x378, scaled up to 720 by one bilinear pass; the HUD '
                             'and text at 720: not the game\'s own picture) and the game\'s frame limiter at 60 '
                             '(mpayne3_frame_lock = 1): 50.9 fps docked in the hotel, the largest height above 50 '
                             '(run DYN_360_432; 396 gives 49.8)',
                             {'banjo_renut_render_height_docked': '378', 'mpayne3_frame_lock': '1'}),
    # MPayne3-nx (2026-12-10): the package default's settings (DEFAULT_KEYS above) as an option beside the others, with
    # renut.toml's logs and diagnostics. renut_default.toml has them with renut_play.toml's.
    # 2026-12-13: the default before the docked range (docked a fixed 378), kept as an option.
    'renut_378_docked_handheld30.toml': (OLD_DEFAULT_WHAT, OLD_DEFAULT_KEYS),
}


def picture_variant(base_text, name, base_name='renut.toml', what=None, keys=None):
    if keys is None:
        what, keys = {**PICTURE_VARIANTS, **TIMING_VARIANTS}[name]
    lines = base_text.splitlines(keepends=True)
    lines[0] = f'# MPayne3-nx (Max Payne 3 on the Switch, Renut\'s renderer on deko3d): {base_name} with {what}\n'
    text = ''.join(lines)
    for key, value in keys.items():
        if name in TIMING_VARIANTS and not re.search(rf'(?m)^{key} = ', text):
            text = set_top_level(text, key, value, what + '.')
            continue
        text, n = re.subn(rf'(?m)^{key} = .*$', f'{key} = {value}', text)
        assert n == 1, (name, key, n)
    return text


def base_tomls():
    """(relative path, text) of the base's Switch tomls: from dist/switch/katamari-nx while it is there, else from the
    repository's first commit (the base's files as copied; the folder is removed from the tree afterwards)."""
    if os.path.isdir(SRC):
        for dirpath, _, files in os.walk(SRC):
            for f in files:
                if f.endswith('.toml'):
                    src = os.path.join(dirpath, f)
                    yield os.path.relpath(src, SRC), open(src, encoding='utf-8', newline='').read()
        return
    git = ['git', '-C', ROOT]
    first = subprocess.check_output(git + ['rev-list', '--max-parents=0', 'HEAD'], text=True).split()[-1]
    prefix = 'dist/switch/katamari-nx/'
    names = subprocess.check_output(git + ['ls-tree', '-r', '--name-only', first, prefix], text=True).split('\n')
    for name in names:
        if name.endswith('.toml'):
            data = subprocess.check_output(git + ['show', f'{first}:{name}'])
            yield name[len(prefix):], data.decode('utf-8')


def main():
    n = 0
    for rel, text in base_tomls():
        f = os.path.basename(rel)
        dst = os.path.join(DST, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, 'w', encoding='utf-8', newline='').write(convert(text, f))
        n += 1
    # renut_720_docked.toml is renut.toml now (720 docked is the default); the picture options in its place.
    stale = os.path.join(DST, 'configs', 'renut_720_docked.toml')
    if os.path.exists(stale):
        os.remove(stale)
        n -= 1
    base = open(os.path.join(DST, 'renut.toml'), encoding='utf-8', newline='').read()
    for name in list(PICTURE_VARIANTS) + list(TIMING_VARIANTS):
        open(os.path.join(DST, 'configs', name), 'w', encoding='utf-8', newline='').write(picture_variant(base, name))
        n += 1
    # MPayne3-nx (2026-12-10, the user's decision): the package's default, carried as mpayne3.toml
    # (tools/package_switch.ps1): renut_play.toml (no render-thread diagnostics, no stack sampler: as runs HH_dyn and
    # HH_dyn2 had the diagnostics) with the default's keys, the same values as the NRO's fixed settings.
    play = open(os.path.join(DST, 'renut_play.toml'), encoding='utf-8', newline='').read()
    default = picture_variant(play, DEFAULT_FILE, 'renut_play.toml', 'the package default (the user\'s decisions of '
                              '2026-12-10, 12-13 and 12-22; the NRO\'s fixed settings carry the same): ' + DEFAULT_WHAT,
                              DEFAULT_KEYS)
    open(os.path.join(DST, DEFAULT_FILE), 'w', encoding='utf-8', newline='').write(default)
    n += 1
    # MPayne3-nx (2026-12-22): the default until today (docked uncapped by the GPU's time), an option. Made from
    # renut_play.toml like the default: its keys the old default's, the two docked even-30 keys at their old values
    # (one refresh an image, 5 s), as set_explicit wrote them into renut_play.toml.
    uncapped = picture_variant(play, UNCAPPED_FILE, 'renut_play.toml', UNCAPPED_WHAT, UNCAPPED_KEYS)
    open(os.path.join(DST, 'configs', UNCAPPED_FILE), 'w', encoding='utf-8', newline='').write(uncapped)
    n += 1
    # MPayne3-nx (2026-12-17, runs E2 and G1): the uncapped setup with a higher top docked, a picture option. Six heights
    # between the ends is for docked's 18-line grid; on handheld's 36-line grid they fall on the same four as before.
    # (Made from the package default until 2026-12-22, when that default became docked an even 30.)
    open(os.path.join(DST, 'configs', 'renut_default_504_docked.toml'), 'w', encoding='utf-8', newline='').write(
        picture_variant(uncapped, 'renut_default_504_docked.toml', UNCAPPED_FILE,
                        'the docked 3D image at 378 to 504 lines in place of 378 to 432 (sharper in the lighter scenes; '
                        '0.5 fps less on average, 1 where the game is near 50: docs/MPayne3-notes.md, "A sharper docked '
                        'picture"). Copy it over mpayne3.toml',
                        {'banjo_renut_dynamic_docked_high': '504', 'banjo_renut_dynamic_steps': '6'}))
    n += 1
    # MPayne3-nx (2026-12-22): configs/renut_default_30_docked.toml (2026-12-21, runs D30A-D30T) is the default now.
    stale30 = os.path.join(DST, 'configs', 'renut_default_30_docked.toml')
    if os.path.exists(stale30):
        os.remove(stale30)
    # MPayne3-nx (2026-12-21 evening, the user: "is it possible to aim for 30 fps docked at 1080P?"): the default with a
    # 1080 screen (the swapchain at 1920x1080, the HUD and text at 1080). Until 2026-12-22 the 3D here was 576 to 1080
    # lines (steps 4: 576 684 792 864 972 1080) against a 30 ms budget: run D10T, the 18-level tour, 424 of 474 windows
    # at 29.5 fps or more (89.5 %), the 3D at a mean 725 lines but swinging (576 18 % of the time, 972-1080 4 %).
    # 2026-12-22 (the user: "Yes, do it", asked "Switch the 1080 option to 540-720 and repackage?"): the default's own 3D
    # (540 to 720 lines, steps 4 on the 36-line grid, budget 32.5), only the screen at 1080. Runs D12T + D12U, 16 levels:
    # 399 of 432 windows (92.4 %) against D10T's 89.2 % and the default's 97.0 % on the same levels; the 3D at 720
    # lines 89 % of the time (mean 713).
    what1080 = ('docked an even 30 as the default with a 1080 screen (the HUD and text at 1920x1080) over the '
                'default\'s 3D image (540 to 720 lines by the GPU\'s time, lower above 32.5 ms a frame), scaled up to '
                '1080 by one bilinear pass: sharper text and menus, the same 3D, a few more misses of 30 (runs D12T + '
                'D12U: 92.4 % of windows at 29.5 fps or more against the default\'s 97 % on the same levels; '
                'docs/MPayne3-notes.md, "Docked at a locked 30"). Handheld is the same. Copy it over mpayne3.toml')
    d1080 = picture_variant(default, 'renut_default_30_docked_1080.toml', DEFAULT_FILE, what1080,
                            {'banjo_renut_display_height_docked': '1080'})
    open(os.path.join(DST, 'configs', 'renut_default_30_docked_1080.toml'), 'w', encoding='utf-8',
         newline='').write(d1080)
    n += 1
    left = []
    for dirpath, _, files in os.walk(DST):
        for f in files:
            t = open(os.path.join(dirpath, f), encoding='utf-8').read()
            if re.search(r'katamari', t, re.I):
                left.append((f, len(re.findall(r'katamari', t, re.I))))
    print(f'{n} tomls written to {DST}; mentions of Katamari left (comments, read by hand): {left}')
    for dirpath, _, files in os.walk(DST):
        for f in files:
            check_top_level(os.path.join(dirpath, f), list(GAME_KEYS) + list(PORT_KEYS) + list(DEFAULT_KEYS))
    sync_builtin()


# MPayne3-nx (2026-12-04): the NRO's fixed settings (app/mpayne3_switch_defaults.toml, compiled in by app/CMakeLists.txt
# and applied before the SD card's mpayne3.toml, the player's options) carried only the depth restore pair of the keys
# above: a player with the built-in settings and the player template ran without every measured speed key (the lazy
# restore, the tiled cache, the native constant setters ...). The console runs were not affected (their tomls are made
# from dist/switch/MPayne3/renut.toml). The same keys now go into the fixed settings too; the NRO takes them at its next
# build (CMake reads the file when it configures).
BUILTIN = os.path.join(ROOT, 'app', 'mpayne3_switch_defaults.toml')


DEFAULT_MARK = '# MPayne3-nx: the package default (the user\'s decision'


def strip_default_block(text):
    """MPayne3-nx (2026-12-22): the fixed settings without the package default's block (its comment, its keys and the
    blank line after it) and without any other top-level line of DEFAULT_KEYS (the first time, 2026-12-10: the old
    lines of 720 lines docked and the base's dynamic range), so the block is written anew, comment and keys together,
    whenever the default changes."""
    lines = text.splitlines(keepends=True)
    out = []
    i = 0
    while i < len(lines):
        if lines[i].startswith(DEFAULT_MARK):
            while i < len(lines) and lines[i].startswith('#'):
                i += 1
            while i < len(lines) and (m := re.match(r'(\w+)\s*=', lines[i])) and m.group(1) in DEFAULT_KEYS:
                i += 1
            if i < len(lines) and not lines[i].strip():
                i += 1
            continue
        out.append(lines[i])
        i += 1
    text = ''.join(out)
    for key in DEFAULT_KEYS:
        text = re.sub(rf'(?m)^{re.escape(key)}\s*=.*\n', '', text)
    return text


def sync_builtin():
    keys = {**GAME_KEYS, **PORT_KEYS}
    text = open(BUILTIN, encoding='utf-8', newline='').read()
    new = text
    for key, (value, why) in keys.items():
        new = set_top_level(new, key, value, why)
    # MPayne3-nx (2026-12-10): the package default's keys, together under one comment (2026-12-22: written anew each time).
    new = strip_default_block(new)
    new = set_top_level_block(new, DEFAULT_KEYS, DEFAULT_MARK[len('# MPayne3-nx: '):] +
                              's, tools/make_mpayne3_tomls.py DEFAULT_KEYS): an even 30\n'
                              '# in both modes. Docked (2026-12-22, "Make it default"): the game\'s limiter at 30, each image held\n'
                              '# for two refreshes, the 3D at 540 to 720 lines by the GPU\'s time (lower above 32.5 ms a frame, 1 s\n'
                              '# after the last change). Handheld (2026-12-10, "Yes, make it default"): the same 30, the 3D at 396\n'
                              '# to 504 lines. The HUD and text at 720 in both modes. Not the game\'s own picture: configs/renut.toml\n'
                              '# is (720 lines, the game\'s own 30), and every toml in configs/ sets these keys itself. Run D30T\n'
                              '# (docked, the 18-level tour): 97 % of 10 s windows at 29.5 fps or more; HH_dyn and HH_dyn2 (handheld,\n'
                              '# moving play): 29.99 fps. The docked setup before, uncapped at 378 to 432 lines with the limiter at\n'
                              '# 60: configs/renut_docked_uncapped.toml. docs/MPayne3-notes.md.')
    if new != text:
        open(BUILTIN, 'w', encoding='utf-8', newline='').write(new)
    check_top_level(BUILTIN, list(keys) + list(DEFAULT_KEYS))
    import tomllib
    data = tomllib.load(open(BUILTIN, 'rb'))
    want = {**{k: v for k, (v, _) in keys.items()}, **DEFAULT_KEYS}
    wrong = {k: data.get(k) for k, v in want.items() if str(data.get(k)).lower() != v.strip('"').lower()}
    assert not wrong, ('the fixed settings disagree with the package keys', wrong)
    print(f'{BUILTIN}: {len(want)} package keys in the fixed settings ({"changed" if new != text else "already there"})')


def check_top_level(path, keys):
    """Each of 'keys' the file sets is at its top level (not inside a table), read back with a TOML parser."""
    import tomllib
    data = tomllib.load(open(path, 'rb'))
    for table, values in data.items():
        if isinstance(values, dict):
            stray = [k for k in values if k in keys]
            assert not stray, (path, table, stray)


def set_keys(src, dst, pairs):
    """A test toml: SRC with each KEY=VALUE set at its top level, written to DST (a console run's toml: the press
    script, the frame lock, a key under test). VALUE is written as it is given (TOML: true, 1, "text")."""
    text = open(src, encoding='utf-8', newline='').read()
    for pair in pairs:
        key, value = pair.split('=', 1)
        text = set_top_level(text, key.strip(), value.strip(), 'this run\'s setting (tools/make_mpayne3_tomls.py --set)')
    open(dst, 'w', encoding='utf-8', newline='').write(text)
    check_top_level(dst, [p.split('=', 1)[0].strip() for p in pairs])
    print(f'{dst}: {len(pairs)} keys set at the top level')


if __name__ == '__main__':
    import sys
    if len(sys.argv) > 3 and sys.argv[1] == '--set':
        # python -P tools/make_mpayne3_tomls.py --set SRC DST KEY=VALUE ...
        set_keys(sys.argv[2], sys.argv[3], sys.argv[4:])
    else:
        main()
