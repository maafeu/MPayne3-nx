MPayne3-nx: Max Payne 3 (Xbox 360, title 5454086B) on the Nintendo Switch
==========================================================================

A ReXGlue static recompilation, built from the ultimate base (renut_nx_ultimate_base: banjo-nx's SDK fork, its
post-codegen CPU passes and reNut's Direct3D-level renderer on plume's deko3d back end; no NVK, no PM4 ring, no EDRAM
model). Your own game files are needed; nothing of the game is in this package except the recompiled code.

Credits: reNut's renderer by masterspike52 (its author permits its reuse in these ports), the ultimate base and its
ports (docs/ultimate-fixes.md), renut-nx, banjo-nx, sa2-nx (input, CPU items), NetherSX2_nx by NaGaa95 (the four-core
layout, MIT), battd_nx (the GPU arena), bejeweled3-nx and the zuma ports (the hot-function method). GPL-3.0 where the
sources are.

SD card layout
--------------
sdmc:/switch/MPayne3/MPayne3.nro         the program
sdmc:/switch/MPayne3/mpayne3.toml        settings, the only toml the NRO reads (see "The tomls")
sdmc:/switch/MPayne3/game_root/          disc 1's files: default.xex and the rest of the disc (extract your ISO;
                                         the ISO itself is not read)
sdmc:/switch/MPayne3/disc2/              disc 2's files, the same way (the game asks for disc 2 part way through)
sdmc:/switch/MPayne3/dlc/                the DLC packages (Xbox 360 LIVE files), installed at the first start into
                                         sdmc:/switch/MPayne3/renut/ (dlc/installed.txt lists them)

The tomls
---------
The settings are compiled into the NRO (app/mpayne3_switch_defaults.toml), and it reads one file over them:
mpayne3.toml. A toml under any other name does nothing and gives no log, so to use one of these, copy it over
mpayne3.toml. Delete mpayne3.toml and the next start writes the player's short default one. A build made with
-DMPAYNE3_BUILTIN_CONFIG=OFF compiles nothing in and reads renut.toml instead; tools/package_switch.ps1 names the
package's copy to match.

The default: an even 30 fps in both modes (the game's frame limiter at 30, each image held for two refreshes of the
display). Docked, the 3D image between 540 and 720 lines; handheld, between 396 and 504. The height is chosen frame by
frame from the GPU's time. The HUD and text are at 720 in both modes, and the 3D image is scaled up to them when it is
below 720. This is not the game's own picture (720 lines). The NRO's built-in settings and the package's mpayne3.toml
(configs/renut_default.toml) both carry it, and the game menu's resolution rows show it (Handheld and Docked dynamic
resolution on). Each toml in configs/ sets these keys itself, so copying one over mpayne3.toml gives that toml's
settings and nothing of the default's. Until 2026-12-22 docked ran uncapped (configs/renut_docked_uncapped.toml).

In configs/:
renut_default.toml the package's default (as above) for playing: the render-thread diagnostics and the stack sampler
                  off. A package carries it as mpayne3.toml.
renut.toml        the game's own picture with logs, profiler and diagnostics on: Renut on deko3d, the Xbox 360's own
                  720 lines handheld and docked, the game's own 30 fps limiter, every exact enhancement on. Nothing in
                  it changes the picture from the game's own: the game's own anti-aliasing, no SMAA, no dynamic
                  resolution. renut_1080_docked.toml draws 1080 lines docked.
renut_play.toml   the same with the render-thread diagnostics off (for playing).
renut_ab.toml     the same with an in-run A/B list, 30 s halves, target 1 as the do-nothing control. Stand still in one
                  place for 10+ minutes; the log's "[renut A/B]" lines give each target.
renut_default_30_docked_1080.toml  the default with a 1080 screen docked: the HUD, menus and text at 1920x1080 over
                  the default's 3D image (540 to 720 lines). Holds 30 a little less often than the default (about
                  92 % of the time against 97 %). Handheld is the same.
renut_docked_uncapped.toml  the default from 2026-12-13 to 12-22: docked as fast as the game goes (the limiter at 60),
                  the 3D image at 378 to 432 lines; about 49 fps on average over the game, not even, under 30 at the
                  nightclub's start. Handheld is the same.
renut_default_504_docked.toml  renut_docked_uncapped.toml with a sharper 3D image docked where there is room: 378 to
                  504 lines (about 0.5 fps less on average, 1 where the game is near 50). Handheld is the same.
renut_378_docked_handheld30.toml  the default before 2026-12-13: docked, the 3D image at a fixed 378 lines.
the others        options that change the picture, one key away from renut.toml each, and test settings
                  (renut_verify.toml, renut_pgo.toml).

Cores
-----
Started from hbmenu the port runs on the three cores a homebrew launch gets. Started from a Sphaira forwarder of
sdmc:/switch/MPayne3/MPayne3.nro it gets the fourth (Sphaira: Homebrew, Max Payne 3, X, Install Forwarder; Address
Space 39-bit; CPU Cores can stay at 3). That forwarder's program id is 05AC36FA568D3000 (worked out from the NRO's
path; mpayne3.toml's banjo_forwarder_program_id names it, and a forwarder of the NRO at another path is found the same
way). At its first start from the forwarder the NRO writes the forwarder's four-core NPDM (NetherSX2_nx's layout,
CPU 0-3) to sdmc:/atmosphere/contents/05AC36FA568D3000/exefs/main.npdm; every launch after that has CPU 0-3 (the
log's "[banjo] system core:" line says whether the fourth core was granted). The game menu's "4-core mode" Off removes
that file again: three cores from the next launch. With four cores the audio output and the renderer's command stage
run on the fourth core, and the game's own threads may use what they leave of it (mpayne3.toml's banjo_system_core = 2;
1 keeps the game's threads on the first three cores). A forwarder runs at the clocks the console gives its own title:
a clock profile made for hbmenu's title does not apply to it. With a clock tool (sys-clk, Horizon OC), a profile for
05AC36FA568D3000 does. On the test console, with the hbmenu title's profile copied to it, four cores were about 12 %
faster than three in moving play at the same clocks.

Gyro aiming
-----------
Off by default. The game menu (A+B+X+Y+L+R) turns it on under Rumble: while aiming, or always. Turning the controller
(the console itself in handheld mode) then turns the view, on top of the right stick. The rows under it set how far, up
and down, the directions, and how much of a hand's shake is faded out. Use the game's own Free Aim with it: with its
lock-on, the game holds the view on the target itself. The keys are mpayne3_gyro and mpayne3_gyro_... in mpayne3.toml.

Skipping cutscenes
------------------
The game lets you skip a cutscene with A once what comes after it has loaded (until then it says STILL LOADING). "Skip
cutscenes" in the game menu, off by default, does it for you: each cutscene skips itself as soon as it can be skipped.
About half of the scenes within the chapters never can, and play on. The key is mpayne3_skip_cutscenes in mpayne3.toml.

Profiling
---------
The ELF (MPayne3.elf) and the source snapshot (source_<commit>.tgz) are the ones this NRO was built from: a console
profile (rex_profile.log, switch_profile_stacks) maps to source lines with them.

State of this port
------------------
See PACKAGE_NOTES.txt (what was tested where: PC, the Ryujinx emulator, the console) and docs/MPayne3-notes.md in the
source snapshot.
