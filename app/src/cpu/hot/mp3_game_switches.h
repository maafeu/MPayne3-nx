// MPayne3-nx (2026-12-14): test runs only: the game's own RAGE switches (key mpayne3_game_switches, empty by
// default; app/src/mpayne3_game_switches.cpp). The switches are set on the first call of sub_8223B7B0, the start-up
// check that skips the attract screens when level, magdemo or disableattract is set. That function has a bulk copy, so
// its hook is the copy's: banjo::hot::TryCustomOverride is the way in (as cpu/hot/mp3_physics_guard.h). It always
// returns false: the copy (or the original) runs as before, after the switches are in place. With the key empty this
// is one test of a static bool.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

namespace mpayne3::switches {
bool Any();
void Apply(uint8_t* base);
}  // namespace mpayne3::switches

namespace banjo::hot::n_8223B7B0 {
inline void Native(PPCContext& ctx, uint8_t* base);  // app/generated/hot/n_8223B7B0.h
}  // namespace banjo::hot::n_8223B7B0

namespace banjo::hot {
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_8223B7B0::Native>(PPCContext&, uint8_t* base) {
  if (mpayne3::switches::Any()) [[unlikely]]
    mpayne3::switches::Apply(base);
  return false;
}
}  // namespace banjo::hot
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
