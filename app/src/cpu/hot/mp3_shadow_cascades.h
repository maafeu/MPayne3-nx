// MPayne3-nx (2026-12-14): a picture option: at most N shadow cascades (the key mpayne3_shadow_cascades_max, 0 = the
// game's own, the default; app/src/mpayne3_shadows.cpp has the key, the log and the in-run A/B 996).
//
// THE GAME
//   The cascade count (the int at 0x830F6A40; docs/MPayne3-notes.md, "The shadow cascades' reach") is set every frame
//   by sub_823D7B88 through sub_824D9838: the area's visual settings give 0-3 (an entry of 1,696 bytes, its float at
//   +1004, at most 3), and 0 (no cascade shadows) when the scene's shadows are off. In play the game sets 2: two
//   cascades, row 1 of the table (to 9 and 30 m in the levels without their own cascade_shadows.dat), and a caster
//   that reaches into both is drawn in both. The shadow map is 44-54 % of a frame's draws in the docked fights, and
//   the draws are what the heavy chapters' CPU pays for (s_nyc2: about 2,000 draws a frame).
//
// THE OPTION
//   With mpayne3_shadow_cascades_max = N (1 or 2), sub_823D7B88's copy runs as before and then the count it set is
//   held to at most N: with 1 the game takes row 0 (one cascade, 0.1 to 20 m in those levels), each caster drawn once,
//   no cascade shadows past 20 m and less shadow detail near the camera. The count is the game's own setting, which it
//   changes itself (3 on the menus, 2 in play, 0 with the shadows off), at the place it sets it, on its own thread, so
//   the frame's readers see a count the game itself could have set. Never raised: 0 stays 0.
//   It changes the picture: a picture option, off by default; the user decides.
//
// HOW IT GETS IN
//   sub_823D7B88 has a bulk copy, so its hook is the copy's: banjo::hot::TryCustomOverride is the way in (as
//   cpu/hot/mp3_game_switches.h). With the key at 0 this is one test of a static value and the copy runs as before.
// Guest addresses may be named in this folder only (tools/direct_calls.py, tools/localize_native.py).
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

namespace mpayne3::shadows {
uint32_t CascadeCap();                              // 0: off (the key, read once; 0 in the in-run A/B 996's off half)
void CascadeNote(uint32_t game, uint32_t capped);  // the log: the game's count and the one left, on a change
inline constexpr uint32_t kCascadeCountVa = 0x830F6A40;
}  // namespace mpayne3::shadows

namespace banjo::hot::n_823D7B88 {
inline void Native(PPCContext& ctx, uint8_t* base);  // app/generated/hot/n_823D7B88.h
}  // namespace banjo::hot::n_823D7B88

namespace banjo::hot {
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_823D7B88::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t cap = mpayne3::shadows::CascadeCap();
  if (cap == 0) [[likely]]
    return false;
  n_823D7B88::Native(ctx, base);
  auto* p = reinterpret_cast<volatile uint32_t*>(base + mpayne3::shadows::kCascadeCountVa);
  const uint32_t game = __builtin_bswap32(*p);
  if (game > cap) {
    *p = __builtin_bswap32(cap);
    REX_CARD(mpayne3::shadows::kCascadeCountVa);
  }
  mpayne3::shadows::CascadeNote(game, game > cap ? cap : game);
  return true;
}
}  // namespace banjo::hot
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
