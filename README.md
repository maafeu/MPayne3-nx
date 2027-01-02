<h1 align=center>MPayne3-nx</h1>

<p align=center>Max Payne 3 (Xbox 360, title 5454086B) on the Nintendo Switch: a static recompilation with a Direct3D-level renderer on deko3d.</p>

The game's own PowerPC code is recompiled to ARM64 with the ReXGlue SDK, and its Direct3D calls are drawn by
[reNut](https://github.com/masterspike52/reNut)'s renderer on deko3d. The port is made from renut_nx_ultimate_base, which
carries the fixes of many Switch ports of Xbox 360 games ([its own readme](docs/ultimate-base-readme.md)). There is a PC
build too (Vulkan), used for making and testing the Switch one.

> [!NOTE]
> You need your own copy of the game, both discs. This repository holds no game files and no code generated from the game.

## State

- The whole story is there: 20 levels on two discs. A script has gone to each of the 193 places the story can be
  continued from, on the PC in one session and on the console, and the whole game has been played from start to end
  without a problem.
- Saves, autosaves and the change of disc work, between any two levels.
- **Made for an even 30 fps in both modes.** Frame rates on a first-model Switch, with a forwarder and the clocks below, at the
  story's own checkpoints, 48 s each:

| level | handheld: windows at 30 | handheld: lowest | docked: windows at 30 | docked: lowest |
|---|---|---|---|---|
| 1 the opening | 20 of 21 | 25.6 | 20 of 21 | 27.6 |
| 3 nightclub | 30 of 39 | 24.1 | 32 of 39 | 25.0 |
| 4 stadium | 37 of 37 | 29.7 | 37 of 37 | 29.8 |
| 5 New York | 16 of 17 | 28.6 | 17 of 17 | 29.9 |
| 6 New York, part 2 | 23 of 23 | 29.9 | 23 of 23 | 29.9 |
| 7 marina | 25 of 26 | 28.0 | 25 of 26 | 28.0 |
| 8 boat | 15 of 17 | 25.7 | 15 of 17 | 27.2 |
| 9 office | 19 of 19 | 29.9 | 19 of 19 | 30.0 |
| 10 fire | 9 of 9 | 29.9 | 10 of 10 | 30.0 |
| 11 favela | 7 of 7 | 30.0 | 7 of 7 | 30.0 |
| 12 favela, part 2 | 26 of 27 | 28.1 | 29 of 30 | 28.1 |
| 13 cemetery | 28 of 29 | 29.4 | 28 of 28 | 29.9 |
| 14 favela, part 3 | 24 of 24 | 29.6 | 24 of 24 | 29.7 |
| 15 bus depot | 31 of 31 | 29.8 | 31 of 32 | 29.2 |
| 16 Panama | 30 of 32 | 29.0 | 32 of 32 | 29.5 |
| 17 hotel | 26 of 26 | 29.8 | 29 of 29 | 29.7 |
| 18 police station | 48 of 48 | 29.9 | 47 of 47 | 29.9 |
| 19 airport | 35 of 35 | 29.9 | 33 of 33 | 29.9 |
| **all** | **449 of 467 (96 %)** | 24.1 | **458 of 471 (97 %)** | 25.0 |

Frames a second, in windows of 10 seconds; "at 30" is 29.5 or more. Levels 2 and 20 have only a movie at their checkpoints. The
slowest place in both modes is the start of the nightclub. In a run of only the hardest places, handheld held 30 in 80 to 89 %
of the windows.

- What limits it is the CPU: all four cores are full in the crowded places, and the work is spread thinly over
  thousands of functions.
- With a clock tool, about one docked start in seven comes up at the console's stock clocks although the tool has a
  profile for the game. The port notices and asks the tool for that profile again (`switch_clock_reassert`): such a start
  is slow for its first half minute only.
- **Not tested**: multiplayer and its DLC, other Switch models, and gyro aiming docked (in handheld it
  works with the Joy-Cons attached).
- Above 720 lines (docked, only when chosen in the in-game menu) a few thin vertical lines can show.

## The picture

The HUD and text are drawn at 720 lines. The 3D image is drawn at up to 720 lines docked and up to 504 in handheld mode, and
scaled up to them when it is lower: its height is chosen frame by frame from the GPU's time (540 to 720 docked, 396 to 504
handheld). The Xbox 360 draws 720. `configs/renut.toml` gives that picture in both modes, slower; the in-game menu
(A+B+X+Y+L+R held together) has the resolution rows.

Gyro aiming is an option of the same menu, off by default: turning the controller turns the view, while aiming or always.
It is added to the stick, not in place of it, and suits the game's own Free Aim best.

"Skip cutscenes", also off by default, makes cutscenes skip themselves as soon as the game allows it (without it, A skips
them, as on the Xbox 360). Between two chapters the movie plays until the next one has loaded (12 and 14 seconds in the two
levels timed on the console), and the game never lets anyone skip about half of the scenes within its chapters.

Everything else aims at the Xbox 360's own picture: every speed-up that is on by default was compared with the game's own
code, or with the picture before it, and gave the same result. What would change the picture is off, with a setting of its
own ([docs/MPayne3-near-exact.md](docs/MPayne3-near-exact.md)).

## On the console

[dist/switch/README.txt](dist/switch/README.txt) is the package's own readme: the folders on the card, the settings
files, the fourth core. In short:

1. `sdmc:/switch/MPayne3/` gets the NRO, `mpayne3.toml`, `game_root/` (disc 1's files) and `disc2/` (disc 2's files). The
   discs are extracted, not kept as images.
2. A Sphaira forwarder of the NRO gives the game the fourth CPU core: about 12 % faster than a start from hbmenu.
3. The figures above are with a clock tool: CPU 1581, GPU 460.8 and memory 1600 MHz in handheld mode; docked CPU 1785 and GPU 921.6,
   with the memory at 1862. At the stock clocks it is much slower.

If the game stops with an error, `sdmc:/switch/MPayne3/rex_crash.log` says why, in which level and in which mode, also with
logging off. It holds nothing personal: please attach it to an issue.

A web page makes the package from the player's own two discs, in the browser:
[MPayne3-nx-installer](https://github.com/maafeu/MPayne3-nx-installer).

## Build

Windows; LLVM clang and the Visual Studio Build Tools for the PC build; devkitA64, libnx and deko3d from
[devkitPro](https://devkitpro.org) for the Switch; Python 3 with `xxhash` and `Pillow`. The base's
[docs/building.md](docs/building.md) explains every step; the names there are its example game's. Here:

1. Extract each disc with `tools/extract_iso.py` into a folder of its own, and make `app/assets` point at disc 1's (the
   folder with `default.xex`).
2. `tools\build_host.bat`, then `tools\build_pc.bat`: the code generator, the passes after it
   (`tools/post_codegen.py`, with this game's `tools/mp3_patch_*.py`) and the shader translator. `tools/run_pc.ps1` runs it.
3. The shaders: `tools/mpayne3_shader_files.py` finds the 3,829 of them in `default.xex` and `common.rpf`;
   `tools/deko3d_shader_package.py` and `tools/deko3d_variant_cache.py` make the Switch's.
4. `tools\build_switch.bat` with `CMAKE_EXTRA=-DBANJO_PGO=use -DBANJO_SWITCH_LTO=ON` and a `BUILD_DIR` of its own (the
   trained and whole-program build), then `tools/package_switch.ps1`. `tools\build_switch_release.bat` makes the NRO for
   the installer, without any shader of the game in it.

| Folder | Contents |
| --- | --- |
| `app/` | The game layer (`app/src/mpayne3_*`, `app/src/cpu/hot/mp3_*`), the renderer (`app/src/renut_engine/gpu`), the shader translator, plume |
| `sdk/` | The ReXGlue SDK with the Switch layer |
| `tools/` | Code generation steps, build and test scripts, measuring tools |
| `pgo-inplace/` | The profile the Switch build is trained with (counts of which code ran, no game code or data) |
| `dist/` | The settings files of the package |
| `docs/` | [MPayne3-near-exact.md](docs/MPayne3-near-exact.md): what is exact in this port and what was counted; the base's own pages ([docs/README.md](docs/README.md)) |

## Credits

- **ChanseyIsTheBest** — the [ultimate base](docs/ultimate-base-readme.md) this port is made from, and the ports in it.
- **[Tom Clay](https://github.com/rexglue/rexglue-sdk)** — the ReXGlue SDK, built on the work of the
  **[Xenia](https://xenia.jp)** team.
- **reNut and [masterspike52](https://github.com/masterspike52/reNut)** — reNut's Direct3D-level renderer (reused with its
  author's permission); reNut's own contributors are credited in [app/README.md](app/README.md).
- **[StevensND](https://github.com/StevensND/nfsmw-nx)** — nfsmw-nx: the Switch layer of the SDK and much of the method.
- **[nebadasSwifty](https://github.com/nebadasSwifty/masseffect-nx)** — masseffect-nx.
- **[hedge-dev](https://github.com/hedge-dev/XenosRecomp)** — XenosRecomp, the Xenos shader translator.
- **[plume](https://github.com/renderbag/plume)** (from UnleashedRecomp), **[deko3d](https://github.com/devkitPro/deko3d)**
  and **[uam](https://github.com/devkitPro/uam)** by fincs, with SwitchWakerHD's uam patches.
- **[devkitPro](https://devkitpro.org) and [switchbrew](https://github.com/switchbrew/libnx)** — devkitA64 and libnx.
- **[KhronosGroup](https://github.com/KhronosGroup/SPIRV-Cross)** — SPIRV-Cross.
- The ports whose fixes are here: [renut-nx](https://github.com/ChanseyIsTheBest/renut-nx),
  [katamari-nx](https://github.com/ChanseyIsTheBest/katamari-nx), [kameo-nx](https://github.com/ChanseyIsTheBest/kameo-nx),
  [bangaio-nx](https://github.com/ChanseyIsTheBest/bangaio-nx), [pacman-nx](https://github.com/ChanseyIsTheBest/pacman-nx),
  [keflings-nx](https://github.com/ChanseyIsTheBest/keflings-nx), [sa2-nx](https://github.com/ChanseyIsTheBest/sa2-nx),
  [futari-nx](https://github.com/ChanseyIsTheBest/futari-nx),
  [feedingfrenzy-nx](https://github.com/ChanseyIsTheBest/feedingfrenzy-nx), the Halo 3, Viva Piñata, Ridge Racer 6, Sonic &
  All-Stars Racing Transformed, Blur and Feeding Frenzy 2 ports, [dishonored-nx](https://github.com/cznn999/dishonored-nx)
  (cznn999), mk9-nx (Thorhax), ds3-nx (VasilkovND) and LostOdysseyRecomp.
- The other libraries listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Legal

No affiliation with Rockstar Games, Take-Two, Microsoft or Nintendo. This repository contains no game files and no code
generated from the game; its icon (`tools/switch/icon`) is the game's cover art, © Rockstar Games. Users must provide their own legally obtained copy, and everything made from it
(`app/generated/`, the shaders) is made on their own computer. Running homebrew requires custom firmware, which violates
Nintendo's ToS and can get a console banned — your call.

Source code is provided under the GPL-3.0 License (see [LICENSE](LICENSE)), like the ports it builds on. The SDK keeps its
BSD-3-Clause license (see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
