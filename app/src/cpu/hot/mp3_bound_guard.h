// MPayne3-nx (2026-12-29): a collision shape that is gone (a tester's crash in release 0.2.1; docs/MPayne3-notes.md): a task of the
// game's workers (sub_82F085E8, a batch of collision queries) tested a query against one shape (sub_82F01938(query, shape,
// ...)) and called the shape's virtual slot 19 (+76: the material of the polygon that was hit), which was no function. Only
// the polyhedron classes have slot 19, and the call is reached for them alone, so the shape's vtable was no longer its own:
// the shape destroyed (or its memory damaged) after the query had begun. Five functions test a query against one shape,
// each with the shape in r4 and "hit" returned in r3: sub_82F01938, sub_82F02920, sub_82F03A08 (bulk copies: the check
// runs in their hooks, TryCustomOverride) and sub_82F04A10, sub_82F057C8 (hooks in app/src/mpayne3_physics_guard.cpp).
//   - At the entry: a shape whose vtable is not in the range of the shape classes' (RTTI: 13 classes derive from
//     rage::phBound, 0x82100D84 to 0x82103234; a destroyed one has a base class's, all below it) is no hit: r3 = 0, and
//     the query goes on to the next one, as the game does for an instance without a shape.
//   - In the query: the thread's shape is kept (g_query_bound), and when a call of no function is the material call on that
//     very shape, it returns material 0 instead of the stop (BadCall, rex/system/bad_call.h).
// A live shape is never flagged, so a normal frame is unchanged: one load, one compare and one store a query.
// Included by cpu/hot/mp3_physics_guard.h (the hot copies) and app/src/mpayne3_physics_guard.cpp (the rest). Guest addresses may
// be named in this folder only (tools/direct_calls.py).
#pragma once
// (as in mp3_physics_guard.h: the Switch build's `ctx` macro is put aside for the parameters' names)
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>
#include <cstring>

namespace mpayne3::physics {
inline constexpr uint32_t kFirstBoundVtable = 0x82100D84;  // rage::phBoundSphere, the lowest of a shape's class
inline constexpr uint32_t kLastBoundVtable = 0x82103234;   // rage::phBoundGeomCullable, the highest
extern constinit thread_local uint32_t g_query_bound;      // the shape this thread's newest query tests
extern constinit bool g_bound_test;                        // mpayne3_physics_dead_bound_test (test runs only)

inline constexpr uint32_t kMaterialSlot = 76;                // the material of a polygon: slot 19
inline constexpr uint32_t kPolyhedronMaterial = 0x8290C650;  // every polyhedron class has this one there

[[gnu::always_inline]] inline uint32_t LoadWord(const uint8_t* base, uint32_t address) {
  uint32_t word;
  std::memcpy(&word, base + address, 4);
  return __builtin_bswap32(word);
}
[[gnu::always_inline]] inline bool BoundGone(uint32_t vtable) {
  return vtable - kFirstBoundVtable > kLastBoundVtable - kFirstBoundVtable;
}
// Counts and logs a query of a shape that is gone; true: no hit (the key on). With the test key, makes one first.
bool GoneBoundQuery(uint8_t* base, uint32_t bound);

// At the entry of a query's test against one shape (r4): true when the test is skipped (r3 = 0, no hit).
[[gnu::always_inline]] inline bool SkipBoundQuery(PPCContext& ctx, uint8_t* base) {
  const uint32_t bound = ctx.r4.u32;
  if (BoundGone(LoadWord(base, bound)) || g_bound_test) [[unlikely]] {
    if (GoneBoundQuery(base, bound)) {
      ctx.r3.u64 = 0;
      return true;
    }
  }
  g_query_bound = bound;
  return false;
}
}  // namespace mpayne3::physics
#pragma pop_macro("ctx")
