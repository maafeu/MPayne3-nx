// MPayne3-nx (2026-12-15): a check of mpayne3_draw_through_physics, in a PC build of its own (-DMP3_RACE_PROBE=1, the
// folder app/out/pc-probe; tools/race_probe_pch.py puts this header into that build's generated prelude). Nothing in
// any other build.
//
// Question: does the game's D3D thread, playing its command list, read guest memory that a physics step writes? If it
// does, playing on through the step could show a half-written value. While the update (sub_82F0A238) runs, every guest
// store of the other threads outside their stacks marks its 16-byte block (W), and every guest access of the D3D thread
// marks its block (R), its own stores apart (S). After the update the main thread waits a little with only R and S open,
// so that a step is compared with much more of the list than plays during it. Then every block in R and W and not in S is
// a possible race: counted by the two host return addresses, with a sample guest address
// (app/src/mpayne3_draw_through_physics.cpp logs them every 10 s).
// Run it with the copies off (--banjo_cpu_native_bulk=false): only the generated files carry the probe.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#if defined(MP3_RACE_PROBE)
#include <cstdint>

extern volatile uint32_t g_mp3_probe_state;  // 0 no step, 1 a step runs, 2 the wait after it (the D3D thread's marks only)
extern __thread uint32_t g_mp3_probe_d3d;    // 1 on the D3D thread
void mp3_probe_note_read(uint32_t ea);
void mp3_probe_note_write(uint32_t ea);
void mp3_probe_begin();
void mp3_probe_end();

[[gnu::always_inline]] static inline uint32_t mp3_probe_read_(uint32_t ea) {
  if (g_mp3_probe_state && g_mp3_probe_d3d) [[unlikely]] mp3_probe_note_read(ea);
  return ea >= 0xE0000000u ? 0x1000u : 0u;
}
[[gnu::always_inline]] static inline void mp3_probe_write_(uint32_t ea) {
  if (g_mp3_probe_state) [[unlikely]] mp3_probe_note_write(ea);
}
#endif
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
