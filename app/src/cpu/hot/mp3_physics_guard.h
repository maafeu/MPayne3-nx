// MPayne3-nx (2026-12-13): a collision pair that holds a destroyed ragdoll collider is skipped (the key
// mpayne3_physics_dead_pair_skip, on; app/src/mpayne3_physics_guard.cpp has the key, the log and the record of
// destructions). Included by app/src/cpu/banjo_hot_prelude.h after the hook machinery, so every shard of the bulk copies
// sees it; only the shard with sub_82F6D2B8's copy uses it.
//
// Run DY_dk3 (2026-12-13, docs/MPayne3-notes.md "Run DY_dk3") ended with "Call to invalid or unregistered function at
// guest address 0x3E9A1CAC" in the checkpoint's reload after RETRY: a physics worker (XT@82C65A78) ran a collision job
// (sub_82F6DCA8 -> sub_82F6DAC8 -> sub_82F6D488 -> sub_82F6D2B8, the pair dispatcher -> sub_82F82860 through its table)
// and called virtual slot 37 (sub_82F6D2A8, an MSVC vcall thunk) on the pair's first collider, which held the vtable
// of rage::phCollider (0x82102044, 34 entries: slot 37 is a float constant) while its type word (+16) said
// articulated (1). Only rage::phArticulatedCollider (vtable 0x8210242C, 38 entries) has slot 37, and RTTI shows no
// other class derived from phCollider. Its constructor (sub_82F43250) calls phCollider's (sub_82F33E88: vtable
// phCollider, type 0) and then sets its own vtable before the type 1, so a collider being made never shows "vtable
// phCollider, type 1 or 2". Its destructor (sub_82F43638) frees its arrays and ends in phCollider's (sub_82F34000),
// which puts back the vtable of phCollider and leaves the type: so the pair held a ragdoll collider already destroyed
// (or its memory being made into another collider). The game would crash or work from freed memory on such a pair.
//
// sub_82F6D2B8 is one of the bulk copies in place, so the check runs in its hook through
// banjo::hot::TryCustomOverride (banjo_hot_guest.h, port 319): before the copy, both colliders of the pair (+168,
// +172) are looked at; a collider whose vtable is neither class's, or phCollider's with type 1 or 2, makes the hook
// return at once (the pair dispatcher writes nothing a caller reads: its registers are the ABI's volatile ones). A live
// collider is never flagged, so every normal pair runs the copy as before: three loads and two compares a pair.
// Guest addresses may be named in this folder only (tools/direct_calls.py, tools/localize_native.py).
// 2026-12-29: a collision query of a shape that is gone: cpu/hot/mp3_bound_guard.h (its three hooks are below).
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

#include "cpu/hot/mp3_bound_guard.h"

namespace mpayne3::physics {
inline constexpr uint32_t kColliderVtable = 0x82102044;     // rage::phCollider
inline constexpr uint32_t kArticulatedVtable = 0x8210242C;  // rage::phArticulatedCollider
inline constexpr uint32_t kPairColliderA = 168;             // the pair's colliders (sub_82F6D2B8: lwz 168(r4), 172(r4))
inline constexpr uint32_t kPairColliderB = 172;
inline constexpr uint32_t kColliderType = 16;               // 1 or 2: articulated (sub_82F6D2B8's table index 2)

// Not a live collider: neither class's vtable, or phCollider's with an articulated type (a destroyed ragdoll's).
[[gnu::always_inline]] inline bool ColliderDead(uint32_t vtable, uint32_t type) {
  if (vtable == kArticulatedVtable) return false;
  if (vtable == kColliderVtable) return type == 1 || type == 2;
  return true;
}

// app/src/mpayne3_physics_guard.cpp: counts and logs a dead collider's pair; true: skip the pair (the key on).
bool DeadColliderPair(uint32_t pair, uint32_t collider, uint32_t vtable, uint32_t type);
}  // namespace mpayne3::physics

namespace banjo::hot::n_82F6D2B8 {
inline void Native(PPCContext& ctx, uint8_t* base);  // app/generated/hot/n_82F6D2B8.h (bulk shard 9)
}  // namespace banjo::hot::n_82F6D2B8

namespace banjo::hot {
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82F6D2B8::Native>(PPCContext& ctx, uint8_t* base) {
  const uint32_t pair = ctx.r4.u32;
  for (const uint32_t at : {mpayne3::physics::kPairColliderA, mpayne3::physics::kPairColliderB}) {
    const uint32_t collider = REX_LOAD_U32(pair + at);
    if (collider == 0) continue;
    const uint32_t vtable = REX_LOAD_U32(collider);
    if (vtable == mpayne3::physics::kArticulatedVtable) continue;
    const uint32_t type = REX_LOAD_U32(collider + mpayne3::physics::kColliderType);
    if (mpayne3::physics::ColliderDead(vtable, type)) [[unlikely]]
      return mpayne3::physics::DeadColliderPair(pair, collider, vtable, type);
  }
  return false;
}
}  // namespace banjo::hot

// 2026-12-29: the three query functions with a bulk copy (shards 0, 4 and 2).
#define MP3_BOUND_QUERY(ID)                                                                                 \
  namespace banjo::hot::n_##ID {                                                                            \
  inline void Native(PPCContext& ctx, uint8_t* base);                                                       \
  }                                                                                                         \
  namespace banjo::hot {                                                                                    \
  template <>                                                                                               \
  [[gnu::always_inline]] inline bool TryCustomOverride<&n_##ID::Native>(PPCContext & ctx, uint8_t* base) {  \
    return mpayne3::physics::SkipBoundQuery(ctx, base);                                                     \
  }                                                                                                         \
  }
MP3_BOUND_QUERY(82F01938)
MP3_BOUND_QUERY(82F02920)
MP3_BOUND_QUERY(82F03A08)
#undef MP3_BOUND_QUERY

#if defined(MP3_RACE_PROBE)  // MPayne3-nx (2026-12-15): the PC build of cpu/hot/mp3_race_probe.h alone
#include "cpu/hot/mp3_race_probe.h"
namespace banjo::hot::n_82F0A238 {
inline void Native(PPCContext& ctx, uint8_t* base);
}
REX_EXTERN(__imp__sub_82F0A238);
namespace banjo::hot {
template <>
[[gnu::always_inline]] inline bool TryCustomOverride<&n_82F0A238::Native>(PPCContext& ctx, uint8_t* base) {
  *reinterpret_cast<volatile uint8_t*>(base + 0x83217991u) = 0;  // as mpayne3_draw_through_physics has it
  mp3_probe_begin();
  __imp__sub_82F0A238(ctx, base);
  mp3_probe_end();
  return true;
}
}  // namespace banjo::hot
#endif
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
