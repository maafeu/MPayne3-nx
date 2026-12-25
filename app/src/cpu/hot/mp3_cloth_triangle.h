// MPayne3-nx (2026-12-16): the cloth's collision with a triangle, sub_82F76118, four particles at a time (exact;
// app/src/mpayne3_cloth_triangle.cpp hooks the function). Include renut_pch.h first.
//
// THE GAME
//   sub_82F76118 (r3 a cloth, r4 its particles, r5 a polygon, r6 a matrix) pushes the cloth's particles out of one
//   triangle: sub_82F587E0 calls it for the twelve triangles of a box, sub_82F58B48 for the polygons of a mesh, each
//   time for every particle (cloth + 148 to cloth + 156). In the marina's jungle (7:1) it and the test it calls
//   (sub_82F58358) were 61 % of a core at the peak and 83 % of the two task threads the main thread waits for; neither
//   had a machine copy on that path (list-swap starts never came near a box in cloth). With the triangle's corners
//   (r5 + 112, 128, 144) and normal (r5 + 208) turned by the matrix into a, b, c and n, o = n * margin + a (the margin:
//   r5 + 96), for each particle p (16 bytes, x y z w):
//     0 > (p - o) . n, else the next one;
//     sub_82F58358: with A = a - p, B = b - p, C = c - p: outside when 0 > (B.C)(A.C) - (C.C)(A.B) or
//       0 > (A.B)(B.C) - (A.C)(B.B), else inside;
//     inside: p = n * (n.o - n.p) + p.
//   One particle a pass, every scalar worked out four times over in the lanes of a vector, through the context.
//
// THE CHANGE
//   Four particles a pass, one component a vector: the same operations on the same values. Exact:
//     - a lane here does what the game's lane does, operation by operation: the dot products as (0 + z) + (y + x),
//       vmaddcfp as REX_VMADDFP. In the tests the "0 +" is left out: it only turns a -0 into +0, and their results are
//       only compared with 0. A NaN compares false in both: "0 > NaN" keeps a particle where it is in the first test
//       and counts as inside in the other two, as in the game.
//     - only a particle the game moves is stored; its fourth word is n.y * (n.o - n.p) + w, as the game's (the turned
//       vectors hold their y there too).
//     - the flush mode is the function's (on).
//     - declined: particles across 0xE0000000 or the address space's end, a count out of range, particles over the
//       cloth's own end word (the game reads it again after each particle).
//   Not reproduced: the function's scratch registers (every one volatile; it returns nothing, and its four callers
//   set what they use after it).
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

namespace mpayne3::cloth {

constexpr uint32_t kTriangleMaxParticles = 4096;

struct TriangleCount {
  uint64_t passes = 0, behind = 0, inside = 0, moved = 0;  // passes of four; with one behind; with one inside; particles
};

// Why a call was not taken: 0 taken, 1 a range, 2 the count, 3 over the cloth.
inline int TriangleRange(uint32_t cloth, uint32_t particles, int32_t from, int32_t end, uint32_t* at, uint32_t* n) {
  if (from < 0 || uint32_t(end - from) > kTriangleMaxParticles || uint32_t(end) > 0x00FFFFFFu) return 2;
  *n = uint32_t(end - from);
  *at = (particles + 16u * uint32_t(from)) & ~0xFu;
  const uint64_t stop = uint64_t(*at) + 16ull * *n;
  if (stop > 0x100000000ull || (stop > 0xE0000000ull && *at < 0xE0000000u)) return 1;
  if (uint64_t(cloth) + 160 > *at && cloth < stop) return 3;
  return 0;
}

// Memory order: x in lane 0.
[[gnu::always_inline]] inline simde__m128 TriangleLoad(const uint8_t* p) {
#if defined(__aarch64__)
  return simde__m128_from_neon_f32(vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))));
#else
  const simde__m128i v = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(p));
  return simde_mm_castsi128_ps(
      simde_mm_shuffle_epi8(v, simde_mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3)));
#endif
}
[[gnu::always_inline]] inline void TriangleStore(uint8_t* p, simde__m128 v) {
#if defined(__aarch64__)
  vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(simde__m128_to_neon_f32(v))));
#else
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(p),
                        simde_mm_shuffle_epi8(simde_mm_castps_si128(v), simde_mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11,
                                                                                         4, 5, 6, 7, 0, 1, 2, 3)));
#endif
}

// raw(ea): the host address of a guest address. n particles at guest address `at` (aligned, checked by TriangleRange).
// mark(ea) before the store of the particle at ea.
template <bool kCount, typename Raw, typename Mark>
[[gnu::always_inline]] inline void TriangleRun(Raw raw, Mark mark, uint32_t at, uint32_t n, uint32_t polygon,
                                               uint32_t matrix, uint8_t* particles, TriangleCount* count) {
  using V = simde__m128;
  const auto add = [](V a, V b) { return simde_mm_add_ps(a, b); };
  const auto sub = [](V a, V b) { return simde_mm_sub_ps(a, b); };
  const auto mul = [](V a, V b) { return simde_mm_mul_ps(a, b); };
  const auto load = [&](uint32_t ea) { return TriangleLoad(raw(ea & ~0xFu)); };
  const V zero = simde_mm_setzero_ps(), one = simde_mm_set1_ps(1.0f);
#define MP3_SPLAT(v, k) simde_mm_shuffle_ps(v, v, SIMDE_MM_SHUFFLE(k, k, k, k))
  const V r0 = load(matrix), r1 = load(matrix + 16), r2 = load(matrix + 32), r3 = load(matrix + 48);
  // vmsum4fp128 of the matrix's columns and (x, y, z, 1): (w + z) + (y + x).
  const auto turn = [&](uint32_t ea) {
    const V v = load(ea);
    return add(add(mul(r3, one), mul(r2, MP3_SPLAT(v, 2))), add(mul(r1, MP3_SPLAT(v, 1)), mul(r0, MP3_SPLAT(v, 0))));
  };
  const V a = turn(polygon + 112), b = turn(polygon + 128), c = turn(polygon + 144);
  const V m = load(polygon + 208);
  const V normal = add(add(zero, mul(r2, MP3_SPLAT(m, 2))), add(mul(r1, MP3_SPLAT(m, 1)), mul(r0, MP3_SPLAT(m, 0))));
  const V margin = load(polygon + 96);
  const V o = REX_VMADDFP(normal, MP3_SPLAT(margin, 0), a);
  const V nx = MP3_SPLAT(normal, 0), ny = MP3_SPLAT(normal, 1), nz = MP3_SPLAT(normal, 2);
  const V ox = MP3_SPLAT(o, 0), oy = MP3_SPLAT(o, 1), oz = MP3_SPLAT(o, 2);
  const V ax = MP3_SPLAT(a, 0), ay = MP3_SPLAT(a, 1), az = MP3_SPLAT(a, 2);
  const V bx = MP3_SPLAT(b, 0), by = MP3_SPLAT(b, 1), bz = MP3_SPLAT(b, 2);
  const V cx = MP3_SPLAT(c, 0), cy = MP3_SPLAT(c, 1), cz = MP3_SPLAT(c, 2);
  const V no = add(add(zero, mul(nz, oz)), add(mul(ny, oy), mul(nx, ox)));
#undef MP3_SPLAT
  const V push = simde_mm_shuffle_ps(normal, normal, SIMDE_MM_SHUFFLE(1, 2, 1, 0));  // x y z y
  const auto dot = [&](V x, V y, V z, V u, V v, V w) { return add(mul(z, w), add(mul(y, v), mul(x, u))); };
  for (uint32_t i = 0; i < n; i += 4) {
    const uint32_t here = n - i;
    const uint8_t* p = particles + 16 * size_t(i);
    // The last one to three: the spare lanes hold the first one again and are masked off.
    const V p0 = TriangleLoad(p), p1 = TriangleLoad(here > 1 ? p + 16 : p);
    const V p2 = TriangleLoad(here > 2 ? p + 32 : p), p3 = TriangleLoad(here > 3 ? p + 48 : p);
    const V t0 = simde_mm_unpacklo_ps(p0, p2), t1 = simde_mm_unpackhi_ps(p0, p2);
    const V t2 = simde_mm_unpacklo_ps(p1, p3), t3 = simde_mm_unpackhi_ps(p1, p3);
    const V x = simde_mm_unpacklo_ps(t0, t2), y = simde_mm_unpackhi_ps(t0, t2), z = simde_mm_unpacklo_ps(t1, t3);
    const V behind = simde_mm_cmpgt_ps(zero, dot(sub(x, ox), sub(y, oy), sub(z, oz), nx, ny, nz));
    const uint32_t lanes = here >= 4 ? 15u : (1u << here) - 1u;
    if constexpr (kCount) ++count->passes;
    if ((uint32_t(simde_mm_movemask_ps(behind)) & lanes) == 0) continue;
    if constexpr (kCount) ++count->behind;
    const V Cx = sub(cx, x), Cy = sub(cy, y), Cz = sub(cz, z);
    const V Ax = sub(ax, x), Ay = sub(ay, y), Az = sub(az, z);
    const V Bx = sub(bx, x), By = sub(by, y), Bz = sub(bz, z);
    const V cc = dot(Cx, Cy, Cz, Cx, Cy, Cz), ac = dot(Ax, Ay, Az, Cx, Cy, Cz), ab = dot(Ax, Ay, Az, Bx, By, Bz);
    const V bc = dot(Bx, By, Bz, Cx, Cy, Cz), bb = dot(Bx, By, Bz, Bx, By, Bz);
    const V out1 = simde_mm_cmpgt_ps(zero, sub(mul(bc, ac), mul(cc, ab)));
    const V out2 = simde_mm_cmpgt_ps(zero, sub(mul(ab, bc), mul(ac, bb)));
    uint32_t in = uint32_t(simde_mm_movemask_ps(simde_mm_andnot_ps(simde_mm_or_ps(out1, out2), behind))) & lanes;
    if (in == 0) [[likely]] continue;
    if constexpr (kCount) ++count->inside;
    alignas(16) float by_lane[4];
    simde_mm_store_ps(by_lane, sub(no, add(add(zero, mul(nz, z)), add(mul(ny, y), mul(nx, x)))));
    do {
      const uint32_t k = uint32_t(__builtin_ctz(in));
      in &= in - 1;
      uint8_t* const to = particles + 16 * size_t(i + k);
      mark(at + 16u * (i + k));
      TriangleStore(to, REX_VMADDFP(push, simde_mm_set1_ps(by_lane[k]), TriangleLoad(to)));
      if constexpr (kCount) ++count->moved;
    } while (in);
  }
}

}  // namespace mpayne3::cloth
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
