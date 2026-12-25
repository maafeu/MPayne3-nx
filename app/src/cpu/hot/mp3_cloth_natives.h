// MPayne3-nx (2026-12-15): the cloth's collision with a capsule, sub_82F75AC8, four particles at a time (exact;
// tools/mp3_patch_cloth.py puts it into the machine copy).
//
// THE GAME
//   sub_82F75AC8 (r3 a cloth, r4 a capsule, r5 its matrix, v1 an offset) pushes the cloth's particles out of one capsule
//   of the body that wears it: 8.0 % of a core in s_nyc2 (a coat; a fifth of it on the main thread, the rest in the
//   cloth jobs the main thread waits for), 0.8 % in the nightclub. With D the matrix's second row, A the capsule's
//   first end, H its length (r4 + 116) and R its radius (r4 + 112), for each particle x (16 bytes, x y z w):
//     r = x + v1;  t = (r - A) . D;  t = 0 > t ? 0 : t > H ? H : t
//     d = r - (D * t + A);  q = d . d;  i = 1 / sqrt(q) (the estimate and one Newton step)
//     x = (d * i) * max(R - (0 >= q ? 0 : q * i), 0) + x
//   It is written for vectors of one particle each, eight particles a pass and then one at a time: every scalar above
//   is worked out four times over, in the four lanes of a vector, and the sixty-odd registers of a pass spill.
//
// THE CHANGE
//   Four particles a pass, one component a vector: the same operations on the same values, each worked out once. And
//   when none of the four is nearer than the radius, the push is x + (d * i) * 0 = x: the estimate, the push and the
//   stores are left out. Exact:
//     - a lane here does what the game's lane does, operation by operation: the dot product as (0 + z) + (y + x),
//       vmaddfp and vnmsubfp as the macros of the generated code (REX_VMX_FUSED_MADD or not), the estimate as
//       REX_VRSQRTEFP (REX_VMX_FAST_ESTIMATES, REX_VMX_ESTIMATE_ONE_STEP), the maximum as rex::ppc::VMaxFp. The flush
//       mode is the function's (on). The loop after the eights does the same per particle, so one loop does for both.
//     - the pass without a push is taken only where x + p * 0 gives x's own bits: q above R^2 by a part in a thousand
//       (the estimate is good to one in 2^16 or better, so R - q * i is below zero) and above 2^-40, q and d's fourth
//       component small enough that d * i is finite, and no component of x a denormal, a -0 (x + 0 would be +0), an
//       infinity or a NaN (the fourth may be +0, which stays +0). Anything else takes the whole pass.
//     - declined: a capsule or an offset with an infinity or a NaN, a range across 0xE0000000 or the address space's
//       end, more than kClothMaxParticles.
//   Not reproduced: the function's scratch registers (every one volatile; it calls nothing and returns nothing).
//
// THE KEYS
//   mpayne3_cloth_capsule (true; exact) and mpayne3_cloth_capsule_verify (false: run it on a copy of the particles, let
//   the original loops run, compare the bytes; a count every 60 s). In-run A/B 991: its off half runs the original
//   loops. app/src/mpayne3_cloth.cpp defines them.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>
#include <cstring>

#include <rex/ppc/diet_ops.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace mpayne3::cloth {

constexpr uint32_t kClothMaxParticles = 4096;

bool CapsuleOn();
bool CapsuleVerifyOn();
void CapsuleNote(int what, uint32_t n);  // 0 taken, 1 a range, 2 the count, 3 a capsule that is not finite
// The verify mode: the particles' copy with the native loop run on it (a block from malloc), and the comparison with what
// the original loops left (frees the block). passes, skipped: of the native run.
struct CapsuleArgs;
void* CapsuleVerifyBegin(const uint8_t* particles, uint32_t n, const CapsuleArgs& c);
void CapsuleVerifyEnd(const uint8_t* particles, uint32_t n, void* block);

#if defined(__aarch64__)
// The capsule, each vector in memory order (x in lane 0).
struct CapsuleArgs {
  float32x4_t offset, d, a;
  float radius, height;
};

// A register image (guest word 0 in host lane 3) in memory order.
inline float32x4_t FromRegister(const void* reg) {
  const float32x4_t r = vrev64q_f32(vld1q_f32(static_cast<const float*>(reg)));
  return vextq_f32(r, r, 2);
}

// n particles at p. The passes of four whose particles all stayed where they were come back in *skipped.
inline bool CapsuleRun(uint8_t* p, uint32_t n, const CapsuleArgs& c, uint32_t* skipped) {
  const auto load = [](const uint8_t* at) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(at))); };
  const auto store = [](uint8_t* at, float32x4_t v) { vst1q_u8(at, vrev32q_u8(vreinterpretq_u8_f32(v))); };
  const auto madd = [](float32x4_t a, float32x4_t b, float32x4_t add) {  // REX_VMADDFP
#if defined(REX_VMX_FUSED_MADD)
    return vfmaq_f32(add, a, b);
#else
    return vaddq_f32(vmulq_f32(a, b), add);
#endif
  };
  const float32x4_t d = c.d, zero = vdupq_n_f32(0.0f), one = vdupq_n_f32(1.0f), half = vdupq_n_f32(0.5f);
  const float32x4_t ox = vdupq_laneq_f32(c.offset, 0), oy = vdupq_laneq_f32(c.offset, 1);
  const float32x4_t oz = vdupq_laneq_f32(c.offset, 2), ow = vdupq_laneq_f32(c.offset, 3);
  const float32x4_t ax = vdupq_laneq_f32(c.a, 0), ay = vdupq_laneq_f32(c.a, 1);
  const float32x4_t az = vdupq_laneq_f32(c.a, 2), aw = vdupq_laneq_f32(c.a, 3);
  const float32x4_t radius = vdupq_n_f32(c.radius), height = vdupq_n_f32(c.height);
  // q above this: farther than the radius whatever the estimate's error, and d * i finite.
  const float near2 = c.radius * c.radius * 1.001f;
  const float32x4_t low = vdupq_n_f32(near2 > 0x1p-40f ? near2 : 0x1p-40f), high = vdupq_n_f32(0x1p100f);
  const float32x4_t wide = vdupq_n_f32(0x1p60f), least = vdupq_n_f32(0x1p-126f);
  bool wrote = false;
  uint32_t same = 0;
  alignas(16) uint8_t last[64];
  for (uint32_t left = n; left != 0;) {
    uint8_t* at = p;
    const uint32_t here = left < 4 ? left : 4;
    if (here != 4) [[unlikely]] {  // the last one to three: in a block of four, the spare ones copies of the first
      for (uint32_t k = 0; k < 4; ++k) std::memcpy(last + 16 * k, p + (k < here ? 16 * k : 0), 16);
      at = last;
    }
    const float32x4_t r0 = load(at), r1 = load(at + 16), r2 = load(at + 32), r3 = load(at + 48);
    const float64x2_t u0 = vreinterpretq_f64_f32(vtrn1q_f32(r0, r1)), u1 = vreinterpretq_f64_f32(vtrn2q_f32(r0, r1));
    const float64x2_t u2 = vreinterpretq_f64_f32(vtrn1q_f32(r2, r3)), u3 = vreinterpretq_f64_f32(vtrn2q_f32(r2, r3));
    const float32x4_t x = vreinterpretq_f32_f64(vtrn1q_f64(u0, u2)), y = vreinterpretq_f32_f64(vtrn1q_f64(u1, u3));
    const float32x4_t z = vreinterpretq_f32_f64(vtrn2q_f64(u0, u2)), w = vreinterpretq_f32_f64(vtrn2q_f64(u1, u3));
    const float32x4_t rx = vaddq_f32(x, ox), ry = vaddq_f32(y, oy), rz = vaddq_f32(z, oz), rw = vaddq_f32(w, ow);
    const float32x4_t px = vmulq_laneq_f32(vsubq_f32(rx, ax), d, 0), py = vmulq_laneq_f32(vsubq_f32(ry, ay), d, 1);
    const float32x4_t pz = vmulq_laneq_f32(vsubq_f32(rz, az), d, 2);
    const float32x4_t along = vaddq_f32(vaddq_f32(zero, pz), vaddq_f32(py, px));
    const float32x4_t t = vbslq_f32(vcgtq_f32(zero, along), zero, vbslq_f32(vcgtq_f32(along, height), height, along));
#if defined(REX_VMX_FUSED_MADD)
    const float32x4_t dx = vsubq_f32(rx, vfmaq_laneq_f32(ax, t, d, 0)), dy = vsubq_f32(ry, vfmaq_laneq_f32(ay, t, d, 1));
    const float32x4_t dz = vsubq_f32(rz, vfmaq_laneq_f32(az, t, d, 2)), dw = vsubq_f32(rw, vfmaq_laneq_f32(aw, t, d, 3));
#else
    const float32x4_t dx = vsubq_f32(rx, vaddq_f32(vmulq_laneq_f32(t, d, 0), ax));
    const float32x4_t dy = vsubq_f32(ry, vaddq_f32(vmulq_laneq_f32(t, d, 1), ay));
    const float32x4_t dz = vsubq_f32(rz, vaddq_f32(vmulq_laneq_f32(t, d, 2), az));
    const float32x4_t dw = vsubq_f32(rw, vaddq_f32(vmulq_laneq_f32(t, d, 3), aw));
#endif
    const float32x4_t q = vaddq_f32(vmulq_f32(dz, dz), vaddq_f32(vmulq_f32(dy, dy), vmulq_f32(dx, dx)));
    const uint32x4_t far = vandq_u32(vandq_u32(vcgtq_f32(q, low), vcltq_f32(q, high)), vcaltq_f32(dw, wide));
    const uint32x4_t plain = vandq_u32(vandq_u32(vcageq_f32(x, least), vcageq_f32(y, least)), vcageq_f32(z, least));
    const uint32x4_t fourth = vorrq_u32(vcageq_f32(w, least), vceqzq_u32(vreinterpretq_u32_f32(w)));
    p += 16 * here;
    left -= here;
    if (vminvq_u32(vandq_u32(vandq_u32(far, plain), fourth)) != 0) {
      ++same;
      continue;
    }
#if defined(REX_VMX_FAST_ESTIMATES)  // REX_VRSQRTEFP
    const float32x4_t e0 = vrsqrteq_f32(q);
    float32x4_t e = vmulq_f32(e0, vrsqrtsq_f32(vmulq_f32(q, e0), e0));
#if !defined(REX_VMX_ESTIMATE_ONE_STEP)
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(q, e), e));
#endif
    e = vbslq_f32(vorrq_u32(vceqq_f32(e0, zero), vceqq_f32(vabsq_f32(e0), vdupq_n_f32(__builtin_inff()))), e0, e);
#else
    const float32x4_t e = vdivq_f32(one, vsqrtq_f32(q));
#endif
    const float32x4_t ee = vmulq_f32(e, e);
#if defined(REX_VMX_FUSED_MADD)  // REX_VNMSUBFP
    const float32x4_t rest = vnegq_f32(vfmaq_f32(vnegq_f32(one), q, ee));
#else
    const float32x4_t rest = vnegq_f32(vsubq_f32(vmulq_f32(q, ee), one));
#endif
    const float32x4_t i = madd(rest, vmulq_f32(half, e), e);
    const float32x4_t away = vbslq_f32(vcgeq_f32(zero, q), zero, vmulq_f32(q, i));
    const float32x4_t push = simde__m128_to_neon_f32(rex::ppc::VMaxFp(
        simde__m128_from_neon_f32(vsubq_f32(radius, away)), simde__m128_from_neon_f32(zero)));
    const float32x4_t nx = madd(vmulq_f32(dx, i), push, x), ny = madd(vmulq_f32(dy, i), push, y);
    const float32x4_t nz = madd(vmulq_f32(dz, i), push, z), nw = madd(vmulq_f32(dw, i), push, w);
    const float32x4_t v0 = vzip1q_f32(nx, nz), v1 = vzip2q_f32(nx, nz), v2 = vzip1q_f32(ny, nw), v3 = vzip2q_f32(ny, nw);
    store(at, vzip1q_f32(v0, v2));
    store(at + 16, vzip2q_f32(v0, v2));
    store(at + 32, vzip1q_f32(v1, v3));
    store(at + 48, vzip2q_f32(v1, v3));
    if (here != 4) [[unlikely]] std::memcpy(p - 16 * here, last, 16 * here);
    wrote = true;
  }
  *skipped = same;
  return wrote;
}
#else
struct CapsuleArgs {};
#endif  // __aarch64__

// Called by the patched copy when the capsule is worked out and before the loops: the particles from..end of the array at
// `particles`. True: the function's work is done; *wrote says whether a particle moved (the caller marks the pages).
// *block not null: the verify mode, the original loops must run and CapsuleVerifyEnd after them.
[[gnu::always_inline]] inline bool Capsule([[maybe_unused]] uint8_t* base, [[maybe_unused]] uint32_t particles,
                                           [[maybe_unused]] int32_t from, [[maybe_unused]] int32_t end,
                                           [[maybe_unused]] const void* offset, [[maybe_unused]] const void* d,
                                           [[maybe_unused]] const void* a, [[maybe_unused]] const void* radius,
                                           [[maybe_unused]] const void* height, [[maybe_unused]] bool* wrote,
                                           [[maybe_unused]] void** block) {
#if defined(__aarch64__)
  if (!CapsuleOn()) return false;
  if (from < 0 || end <= from || uint32_t(end - from) > kClothMaxParticles || uint32_t(end) > 0x00FFFFFFu) [[unlikely]] {
    CapsuleNote(2, uint32_t(end - from));
    return false;
  }
  const uint32_t n = uint32_t(end - from), ea = (particles + 16u * uint32_t(from)) & ~0xFu;
  const uint64_t stop = uint64_t(ea) + 16ull * n;
  if (stop > 0x100000000ull || (stop > 0xE0000000ull && ea < 0xE0000000u)) [[unlikely]] {
    CapsuleNote(1, n);
    return false;
  }
  CapsuleArgs c;
  c.offset = FromRegister(offset);
  c.d = FromRegister(d);
  c.a = FromRegister(a);
  c.radius = static_cast<const float*>(radius)[0];
  c.height = static_cast<const float*>(height)[0];
  const float32x4_t both = {c.radius, c.height, 0.0f, 0.0f};
  const uint32x4_t most = vmaxq_u32(vmaxq_u32(vreinterpretq_u32_f32(vabsq_f32(c.offset)), vreinterpretq_u32_f32(vabsq_f32(c.d))),
                                    vmaxq_u32(vreinterpretq_u32_f32(vabsq_f32(c.a)), vreinterpretq_u32_f32(vabsq_f32(both))));
  if (vmaxvq_u32(most) >= 0x7F800000u) [[unlikely]] {
    CapsuleNote(3, n);
    return false;
  }
#if defined(REX_PHYS_HOST_OFFSET)
  uint8_t* p = base + ea + REX_PHYS_HOST_OFFSET(ea);
#else
  uint8_t* p = base + ea;
#endif
  CapsuleNote(0, n);
  if (CapsuleVerifyOn()) [[unlikely]] {
    *block = CapsuleVerifyBegin(p, n, c);
    return false;
  }
  uint32_t skipped = 0;
  *wrote = CapsuleRun(p, n, c, &skipped);
  return true;
#else
  return false;
#endif
}

}  // namespace mpayne3::cloth
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
