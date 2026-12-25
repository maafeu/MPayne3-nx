# Max Payne 3: what is exact, what is near-exact, and what was counted

The porting prompt's step 1 and step 7 censuses for this game (5454086B), on the PC build (Vulkan, Renut) at the title
screen and frontend. Every key that would change a result stays off by default ("pixel-identical by default"); the
counts below say what each would touch if it were turned on. Raw outputs: `out/census/` and `out/pc_runs/cg13_census/`
(game-derived, not committed).

## Calling-convention censuses (step 2)

| Census | Tool | Result | Verdict |
|---|---|---|---|
| Vector registers read on entry | `tools/cc_entry_census.py` | 64,571 functions; 1,685 read a vector register on entry (v127 / v126 / v1 / v2 / v125 most: the save/restore helpers' and arguments'). Of the 26,572 pointer-reached functions, five read v0 or v32-v63 on entry: v50 in sub_82F6BDA0 / 82F6CB78 / 82F6C8B8, v63 in sub_82F302F0 / 82F4A9F0 | v50: `vpkuwus128` counted as reading its destination (it writes all of it): false positives, not listed. v63: real (`vrlimi128 v59,v63,7,0` merges into a value the caller left), listed in `app/config/scratch_vectors_read_on_entry.txt`, so the copy keeps v63 across those entries |
| Registers read after an indirect call | `tools/cc_exit_census.py` | 34,625 indirect call sites; 13 read an EXIT_DEAD register after the call, all r0, all in sub_830BE480 (XDK library code) | Every one reaches `twi 31,r0,22`, a trap that always fires (an assertion's break); r0 is its operand but does not decide it. Not a real read: nothing to keep |
| Built pointers into code | `tools/built_ptr_scan.py` | 0 candidates (64,832 functions registered, 45,261 `.pdata` functions) | Nothing to add |
| Data words pointing into code | `tools/data_code_ptrs.py` (this port) | 71 targets after a `b` / `blr` / `bctr`; 37 were functions codegen had merged into their neighbour (7 static initializers, 30 vtable thunks and members), the rest SEH targets, `.pdata` restgpr entries, padding | The 37 are registered (handoff 1); the first PC run's "bad call" came from one of them |

## Float and integer exactness (cumulative over the 180 s census run)

| # | What | Count | Meaning |
|---|---|---|---|
| 1 | Signalling NaNs through float copy stores | 0 | a copy that skips the quieting would change nothing here |
| 2 | NaNs into float-to-integer conversions | 0 | |
| 3 / 4 | FPSCR writes / reads | 252,120 / 252,120; changing the mode 0, to a mode other than nearest 0 | the game always runs round-to-nearest |
| 5 | Integer compares copying XER[SO] = 1 | 0 | |
| 17 | Signed divisions by zero, INT_MIN / -1, unsigned divisions by zero | 0 / 0 / 0 | |
| 32 | Words written by guest compare-and-swaps | 4,822, of them 4,257 by one thread only (257,950 of 2,230,584 CAS) | |
| 34 / 57 | Single-object waits that succeeded / polls / polls timed out | 820,981 / 86,557 / 19,393 | |
| 38 | Card marks of the generated tree / the copies' run marks | 8,323,692,493 / 0 | |
| 41 | Float compares with a NaN | 1,363,635 | exact handling needed; nothing to relax |
| 42 | Vector max/min with a differing lane | 37,572 of 22,661,025 | the exact form stays |
| 43 | exp memo hits / misses | 0 / 0 | key off (unused here) |
| 49 | Resampling blocks at a ratio other than 1 | 0 | |
| ssasr | Denormal singles through float copies; single ops with a non-single input | 2; 0 of 464,898,209 | |
| ssasr | Stale frame words (poison word written / read) | 0 / 0 | |

## CG-13: one flush mode (the Switch build leaves out `msr fpcr`)

`tools/cg13_census` (PC, 17 windows of 10 s at the title screen; exit code 2 is the script's "sites found"):

- About 110,000-125,000 flush-mode switches a second in the game code; 57,766 FPU-mode regions a second.
- **17 of 17 windows met denormals**: at most 8,108 regions and 1,127 any-mode cold paths a second, so the one-mode
  build would change results there. CG-13 stays **off** (exact) by default.

The sites, by share of the flush-mode switches counted (cumulative 1,355,863 among 30 sites):

| Share | Mode | Function | Instruction |
|---|---|---|---|
| 76.8 % | on | sub_8221C7B0 (renut_recomp.123.cpp:1631) | `vcmpeqfp128 v56,v1,v59` |
| 9.0 % | on | sub_8221C910 (renut_recomp.165.cpp:1228) | `vlogefp128 v54,v55` |
| 5.2 % | ? | sub_82C26BF8 (renut_recomp.238.cpp:23176) | `stfs f12,0(r27)` |
| 5.2 % | ? | sub_82C26BF8 (renut_recomp.238.cpp:22797) | `lfs f12,0(r27)` |
| 1.7 % | on | sub_82FCD8E8 (renut_recomp.226.cpp:34035) | `ble cr6,0x82fcdc50` |
| 1.2 % | on | sub_82C2D488 (renut_recomp.190.cpp:26126) | `vlogefp128 v52,v54` |
| 0.1 % | on | sub_82C27E28 (renut_recomp.209.cpp:22462) | `vmsum4fp128 v58,v59,v59` |
| the rest | | banjo::FormsSelfCheck | the self-check's own deliberate denormals at start-up |

What would make CG-13 safe for this game: the first two sites are vector compares and logs on values that can be
denormal (a vector compare in flush mode treats a denormal as zero); each would need its own proof that the inputs
are never denormal there, or a site-local exact form. Not done: the gain is the cost of the mode switch only, and
the console decides whether it matters (step 6).

## Threading keys (ports 401-404)

Per second on average: 12,759 handle lookups (199 found the lock taken: `kernel_handle_lookup_striped` would help),
2,469 critical-section waits (`kernel_critsec_direct_futex`). The census says both are fine to try; each is turned
on in this game's toml only after its check run with it on is clean on the PC and in Ryujinx (no thread stuck, no
error). Not yet turned on.

## Step 7 in gameplay (2026-12-03, census_play)

The prompt asks for the counts "in gameplay, not menus". `tools/cg13_census.ps1 -Name census_play` ran 300 s on the
PC with the press script (into the hotel level at about 70 s, then the sticks wandering and the R / RT presses from
205 s), the restore keys and `mpayne3_frame_lock = 1`. `tools/census_gameplay.py out/pc_runs/census_play/census_play.log
--start '^\[2026-12-03 09:15:3'` takes the cumulative lines' difference from the last line before gameplay (09:15:24)
to the end (09:19:14): 230 s of gameplay.

| Key (prompt letter) | What was counted, in gameplay | Count | Verdict |
|---|---|---|---|
| a: #1 / #2 / #17 / #5 | signalling NaNs at float copy stores / NaNs into float-to-integer conversions / divisions by zero and INT_MIN / -1 / integer compares copying XER[SO] = 1 | 0 / 0 / 0, 0, 0 / 0 | these four are clear: a form that skips them changes nothing in this game. Left at the base's defaults (the forms are exact either way) |
| a: #41 | float compares with a NaN | 18,967,914 | exact handling needed: stays exact |
| a: #42 | vector max/min with a differing lane | 2,578,714 of 642,560,054 | stays exact |
| a: #3 / #4 | FPSCR writes; changing the mode | 333,674; 0 (never other than nearest) | nothing to do |
| d | stale frame words (poison word written / read) | 0 / 0 | trivially 0: no store-elision build was made. Nothing to turn on |
| g | single ops with an input that is not a single | 0 of 1,047,201,668 | relaxed single floats would change no result counted here, but it is a result-changing key: **off**, the user's decision |
| h | denormal singles through float copies | 0 in gameplay; 20 over the whole run (2 and 18 in two loading windows) | **off**: the loading screens meet them |
| #32 | words written by guest compare-and-swaps | 2 (1,947,039 of 11,169,505 CAS by one thread only) | nothing to do |
| #38 | the copies' run marks | 0 of 7,879,614,883 card marks | nothing to do |
| #43 / #49 | exp memo; resampling at a ratio other than 1 | 0 / 0 | unused here |
| CG-13 | windows with denormal operands or underflows | 29 of 29 (at most 10,800 regions and 521 any-mode cold paths a second; about 1.9 M flush-mode switches a second) | **off**. 73.4 % of the switches are `vcmpeqfp128` in sub_8221C7B0, 25.6 % `vlogefp128` in sub_82C2D488 / sub_8221C910 (the title screen's two plus a third in gameplay), scalar `lfs f30,116(r1)` in sub_827F4410. Each would need its own proof |
| verify | generated-code self-checks, r1 mirror, stack forwards | 0 differences each | the generated code is right |
| k: `kernel_handle_lookup_striped` | handle lookups | 57,072 a second, 334 found the lock taken | census fine; check runs below |
| k: `kernel_critsec_direct_futex` | critical-section waits | 16,397 a second | census fine (Switch only); check runs below |
| k: `thread_mutant_acquire_fast` | mutant waits | 40 a second | **off**: too few to matter |
| k: `thread_event_pulse_exact` | PulseEvent / SignalObjectAndWait on an event | 0 / 0 | **off**: unused |

## Kernel calls

The 16 most called kernel exports (cumulative over the run; about 183,000 a second): KeDelayExecutionThread
33,562,046 (Sleep / SwitchToThread spins: see the notes' frame pacing section), KeTlsGetValue 801,598,
NtWaitForSingleObjectEx 528,493, NtReleaseSemaphore 334,107, NtSetEvent 79,246, NtWaitForMultipleObjectsEx 72,240,
NtReleaseMutant 67,528, KeWaitForMultipleObjects 63,655, KeSetEvent 63,654, XamInputGetState 41,456.
