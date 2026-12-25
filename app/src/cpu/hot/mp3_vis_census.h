// MPayne3-nx (2026-12-14): PC only, a diagnostic (mpayne3_vis_census, off): the main thread's visibility items
// (sub_82953408, which has a bulk copy, so its hook is the copy's: banjo::hot::TryCustomOverride is the way in, as
// cpu/hot/mp3_physics_guard.h). With the key on, the item is timed around the copy and recorded
// (app/src/mpayne3_vis_census.cpp); off, the copy's hook runs as before. Nothing on the Switch.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

#if !REX_PLATFORM_SWITCH

namespace mpayne3::vis {
bool CensusOn();
void Run(PPCContext& ctx, uint8_t* base, void (*fn)(PPCContext&, uint8_t*));
}  // namespace mpayne3::vis

namespace banjo::hot::n_82953408 {
inline void Native(PPCContext& ctx, uint8_t* base);
}

namespace banjo::hot {
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82953408::Native>(PPCContext& ctx, uint8_t* base) {
  if (!mpayne3::vis::CensusOn()) [[likely]]
    return false;
  mpayne3::vis::Run(ctx, base, &n_82953408::Native);
  return true;
}
}  // namespace banjo::hot

#endif  // !REX_PLATFORM_SWITCH
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
