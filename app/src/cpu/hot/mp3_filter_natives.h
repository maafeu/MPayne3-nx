// MPayne3-nx (2026-12-15): the mixer's filter cascade, sub_82C25C30: its channels side by side (exact).
//
// THE GAME
//   sub_82C25C30 runs a second-order filter (one or two stages, the byte at +277 of r3) in place over each enabled
//   channel (the mask at +276) of a planar buffer: r6 samples a channel, r7 channels, the first at r5. Its five
//   coefficients are the same for all channels (+156 .. +172: b0, b1, b2, a1, a2); the state of the k-th enabled
//   channel is four singles at +176, +200, +224 and +248, each + 4k. For a sample x:
//     y = x * b0 + s0      (fmadds)
//     z = y * b0 + s2      (fmadds; the second stage)
//     s0 = (x * b1 - y * a1) + s1     s1 = x * b2 - y * a2     (fmuls, fmsubs, fadds)
//     s2 = (y * b1 - z * a1) + s3     s3 = y * b2 - z * a2
//   and the sample becomes z (one stage: y). At a channel's end a state whose exponent is 0 becomes 0.
//   Every sample waits for the one before it (about 28 cycles on the A57), so the function's time is the number of
//   channels times that chain: 2.4 % of a core in the later chapters.
//
// THE CHANGE
//   No channel reads what another one writes: up to six channels go through the chain side by side, one lane each.
//   The same operations in the same order on the same values: fmadds, fmuls and fadds on singles round once to single,
//   as FMLA, FMUL and FADD do on a lane (the copy's own REX_FMADDS_KNOWN is the scalar FMADD); flush to zero is off in
//   both (the function's disableFlushMode comes first); x * b - t is made as x * b + (-t), with -t = y * (-a), which are
//   the same numbers (a rounded product's sign is its factors'). Two NaNs at once in one operation may come out as the
//   other one's payload.
//   Declined (the original statements run): no samples or more than kFilterMaxN, more than six channels, a range
//   across 0xE0000000, the samples overlapping the object.
//   Not reproduced: the scratch below the stack pointer and in the volatile registers.
//
// THE KEYS
//   mpayne3_filter_cascade (true; exact) and mpayne3_filter_cascade_verify (false: run on a copy, let the original run,
//   compare every sample and state). In-run A/B 977: its off half runs the original statements. app/src/
//   mpayne3_filter.cpp defines them; tools/mp3_patch_filter.py puts the call into app/generated/hot/n_82C25C30.h;
//   tools/tests/filter_test.cpp compares the loop with the original's instructions.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>
#include <cstring>

#include "cpu/hot/mp3_silence.h"

#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__FMA__)
#include <immintrin.h>
#endif

namespace mpayne3::filter {

constexpr uint32_t kFilterMaxN = 512;
constexpr uint32_t kFilterMaxChannels = 6;  // (a state row's length in the object)
constexpr uint32_t kFilterLanes = 8;
// The states' places in the object: s0 .. s3 of the k-th enabled channel at + 4k.
constexpr uint32_t kFilterState[4] = {176, 200, 224, 248};

bool CascadeOn();
bool CascadeVerifyOn();
void CascadeNote(int what, uint32_t n);  // 0 taken, 1 the ranges, 2 the sizes

#if defined(__aarch64__) || defined(__FMA__)
inline constexpr bool kCascadeExact = true;

struct CascadeJob {
  uint8_t* io[kFilterLanes];  // the enabled channels' samples, big-endian
  float state[4][kFilterLanes];
  float b0, b1, b2, a1, a2;
  uint32_t n, channels;
  bool two;  // two stages
};

#if defined(__aarch64__)
using V4 = float32x4_t;
[[gnu::always_inline]] inline V4 VSplat(float f) { return vdupq_n_f32(f); }
[[gnu::always_inline]] inline V4 VLoad(const float* p) { return vld1q_f32(p); }
[[gnu::always_inline]] inline void VStore(float* p, V4 v) { vst1q_f32(p, v); }
[[gnu::always_inline]] inline V4 VFma(V4 a, V4 b, V4 c) { return vfmaq_f32(c, a, b); }  // a * b + c
[[gnu::always_inline]] inline V4 VMul(V4 a, V4 b) { return vmulq_f32(a, b); }
[[gnu::always_inline]] inline V4 VAdd(V4 a, V4 b) { return vaddq_f32(a, b); }
[[gnu::always_inline]] inline V4 VGuest(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
[[gnu::always_inline]] inline void VToGuest(uint8_t* p, V4 v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); }
[[gnu::always_inline]] inline void VTranspose(V4 (&r)[4]) {
  const V4 a = vtrn1q_f32(r[0], r[1]), b = vtrn2q_f32(r[0], r[1]);
  const V4 c = vtrn1q_f32(r[2], r[3]), d = vtrn2q_f32(r[2], r[3]);
  const auto lo = [](V4 x, V4 y) {
    return vreinterpretq_f32_f64(vtrn1q_f64(vreinterpretq_f64_f32(x), vreinterpretq_f64_f32(y)));
  };
  const auto hi = [](V4 x, V4 y) {
    return vreinterpretq_f32_f64(vtrn2q_f64(vreinterpretq_f64_f32(x), vreinterpretq_f64_f32(y)));
  };
  r[0] = lo(a, c);
  r[1] = lo(b, d);
  r[2] = hi(a, c);
  r[3] = hi(b, d);
}
#else
using V4 = __m128;
inline V4 VSplat(float f) { return _mm_set1_ps(f); }
inline V4 VLoad(const float* p) { return _mm_loadu_ps(p); }
inline void VStore(float* p, V4 v) { _mm_storeu_ps(p, v); }
inline V4 VFma(V4 a, V4 b, V4 c) { return _mm_fmadd_ps(a, b, c); }
inline V4 VMul(V4 a, V4 b) { return _mm_mul_ps(a, b); }
inline V4 VAdd(V4 a, V4 b) { return _mm_add_ps(a, b); }
inline __m128i VSwap(__m128i v) {
  return _mm_shuffle_epi8(v, _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3));
}
inline V4 VGuest(const uint8_t* p) {
  return _mm_castsi128_ps(VSwap(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p))));
}
inline void VToGuest(uint8_t* p, V4 v) {
  _mm_storeu_si128(reinterpret_cast<__m128i*>(p), VSwap(_mm_castps_si128(v)));
}
inline void VTranspose(V4 (&r)[4]) { _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]); }
#endif

// MPayne3-nx (2026-12-15): whether the channels' samples and states are all 0 and the coefficients finite: the run would
// leave them so (app/src/cpu/hot/mp3_silence.h).
inline bool CascadeSilent(const CascadeJob& j) {
  if ((j.n & 3) != 0) return false;
  for (uint32_t c = 0; c < j.channels; ++c)
    if (!::mpayne3::silence::Zero(j.io[c], 4 * j.n)) return false;
  uint32_t any = 0;
  for (const auto& row : j.state)
    for (uint32_t c = 0; c < j.channels; ++c) {
      uint32_t u;
      std::memcpy(&u, &row[c], 4);
      any |= u << 1;
    }
  if (any != 0) return false;
  const float factors[5] = {j.b0, j.b1, j.b2, j.a1, j.a2};
  for (const float f : factors) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    if ((u & 0x7F800000u) == 0x7F800000u) return false;
  }
  return true;
}

// One sample of four channels through the one or two stages.
template <bool kTwo>
[[gnu::always_inline]] inline V4 CascadeStep(V4 x, V4 (&s)[4], V4 b0, V4 b1, V4 b2, V4 na1, V4 na2) {
  const V4 y = VFma(x, b0, s[0]);
  s[0] = VAdd(VFma(x, b1, VMul(y, na1)), s[1]);
  s[1] = VFma(x, b2, VMul(y, na2));
  if constexpr (!kTwo) return y;
  const V4 z = VFma(y, b0, s[2]);
  s[2] = VAdd(VFma(y, b1, VMul(z, na1)), s[3]);
  s[3] = VFma(y, b2, VMul(z, na2));
  return z;
}

// kWide vectors of four channels. A lane without a channel reads and writes the spare line (zeros, and its state 0).
template <bool kTwo, int kWide>
[[gnu::hot, gnu::noinline]] inline void CascadeRun(CascadeJob& j) {
  alignas(16) uint8_t spare[4 * kFilterMaxN];
  uint8_t* io[4 * kWide];
  const uint32_t n = j.n;
  if (j.channels < 4 * kWide) std::memset(spare, 0, 4 * size_t(n));
  for (uint32_t c = 0; c < 4 * kWide; ++c) io[c] = c < j.channels ? j.io[c] : spare;
  V4 s[kWide][4];
  for (int w = 0; w < kWide; ++w)
    for (int k = 0; k < 4; ++k) s[w][k] = VLoad(j.state[k] + 4 * w);
  const V4 b0 = VSplat(j.b0), b1 = VSplat(j.b1), b2 = VSplat(j.b2), na1 = VSplat(-j.a1), na2 = VSplat(-j.a2);
  uint32_t i = 0;
  for (; i + 4 <= n; i += 4) {
    V4 x[kWide][4];
    for (int w = 0; w < kWide; ++w) {
      for (int c = 0; c < 4; ++c) x[w][c] = VGuest(io[4 * w + c] + 4 * size_t(i));
      VTranspose(x[w]);
    }
    for (int t = 0; t < 4; ++t)
      for (int w = 0; w < kWide; ++w) x[w][t] = CascadeStep<kTwo>(x[w][t], s[w], b0, b1, b2, na1, na2);
    for (int w = 0; w < kWide; ++w) {
      VTranspose(x[w]);
      for (int c = 0; c < 4; ++c) VToGuest(io[4 * w + c] + 4 * size_t(i), x[w][c]);
    }
  }
  for (; i < n; ++i)
    for (int w = 0; w < kWide; ++w) {
      alignas(16) float f[4];
      for (int c = 0; c < 4; ++c) {
        uint32_t u;
        std::memcpy(&u, io[4 * w + c] + 4 * size_t(i), 4);
        u = __builtin_bswap32(u);
        std::memcpy(f + c, &u, 4);
      }
      VStore(f, CascadeStep<kTwo>(VLoad(f), s[w], b0, b1, b2, na1, na2));
      for (int c = 0; c < 4; ++c) {
        uint32_t u;
        std::memcpy(&u, f + c, 4);
        u = __builtin_bswap32(u);
        std::memcpy(io[4 * w + c] + 4 * size_t(i), &u, 4);
      }
    }
  for (int w = 0; w < kWide; ++w)
    for (int k = 0; k < 4; ++k) VStore(j.state[k] + 4 * w, s[w][k]);
}

// The whole call: the loop for its shape, then the states with exponent 0 made 0 (with one stage s2 and s3 too, which
// the original loads, tests and puts back).
inline void CascadeAll(CascadeJob& j) {
  if (j.channels > 4) {
    if (j.two) CascadeRun<true, 2>(j); else CascadeRun<false, 2>(j);
  } else {
    if (j.two) CascadeRun<true, 1>(j); else CascadeRun<false, 1>(j);
  }
  for (auto& row : j.state)
    for (uint32_t c = 0; c < j.channels; ++c) {
      uint32_t u;
      std::memcpy(&u, &row[c], 4);
      if ((u & 0x7F800000u) == 0) row[c] = 0.0f;
    }
}
#else
inline constexpr bool kCascadeExact = false;
#endif

#if !defined(MP3_FILTER_TEST)
bool CascadeRangesApart(uint32_t obj, uint32_t io, uint32_t bytes);  // (cold; app/src/mpayne3_filter.cpp)
#if defined(__aarch64__) || defined(__FMA__)
void CascadeVerifyBegin(const CascadeJob& j, const uint8_t* obj);
#endif
void CascadeVerifyEnd();

// The last object and buffer found apart (the mixer's thread alone runs the filter).
inline thread_local uint64_t t_cascade_apart[2];

// Called by the patched copy once it has found the filter on and a channel count above 0 (flush mode off): obj = r3,
// io = r5, n = r6, channels = r7. True: every channel is done.
template <class Mark>
[[gnu::always_inline]] inline bool Cascade([[maybe_unused]] uint8_t* base, [[maybe_unused]] uint32_t obj,
                                           [[maybe_unused]] uint32_t io, [[maybe_unused]] uint32_t n,
                                           [[maybe_unused]] uint32_t channels, [[maybe_unused]] bool* verifying,
                                           [[maybe_unused]] Mark mark) {
#if defined(__aarch64__) || defined(__FMA__)
  if (!CascadeOn()) return false;
  if (n == 0 || n > kFilterMaxN || channels > kFilterMaxChannels) [[unlikely]] {
    CascadeNote(2, n);
    return false;
  }
  const uint32_t bytes = 4 * n * channels;
  const uint64_t key[2] = {uint64_t(obj) << 32 | io, bytes};
  if (key[0] != t_cascade_apart[0] || key[1] != t_cascade_apart[1]) [[unlikely]] {
    if (!CascadeRangesApart(obj, io, bytes)) {
      CascadeNote(1, n);
      return false;
    }
    t_cascade_apart[0] = key[0];
    t_cascade_apart[1] = key[1];
  }
  const auto host = [base](uint32_t ea) {
#if defined(REX_PHYS_HOST_OFFSET)
    return base + ea + REX_PHYS_HOST_OFFSET(ea);
#else
    return base + ea;
#endif
  };
  uint8_t* const o = host(obj);
  const auto single = [o](uint32_t at) {
    uint32_t u;
    std::memcpy(&u, o + at, 4);
    u = __builtin_bswap32(u);
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  };
  const uint32_t mask = o[276];
  CascadeJob j;
  j.channels = 0;
  for (uint32_t c = 0; c < channels; ++c)
    if (mask >> c & 1) j.io[j.channels++] = host(io + 4 * n * c);
  CascadeNote(0, n);
  if (j.channels == 0) return true;
  j.two = o[277] != 0;
  j.n = n;
  j.b0 = single(156);
  j.b1 = single(160);
  j.b2 = single(164);
  j.a1 = single(168);
  j.a2 = single(172);
  for (int k = 0; k < 4; ++k)
    for (uint32_t c = 0; c < kFilterLanes; ++c)
      j.state[k][c] = c < j.channels ? single(kFilterState[k] + 4 * c) : 0.0f;
  if (CascadeVerifyOn()) [[unlikely]] {
    CascadeVerifyBegin(j, o);
    *verifying = true;
    return false;
  }
  if (::mpayne3::silence::On()) {
    const bool silent = CascadeSilent(j);
    ::mpayne3::silence::Note(::mpayne3::silence::kCascade, silent);
    if (silent) return true;
  }
  const auto pages = [&mark](uint32_t from, uint32_t size) {
    for (uint64_t p = from & ~0xFFFu; p < uint64_t(from) + size; p += 0x1000) mark(uint32_t(p));
  };
  for (uint32_t c = 0; c < channels; ++c)
    if (mask >> c & 1) pages(io + 4 * n * c, 4 * n);
  pages(obj + kFilterState[0], kFilterState[3] + 4 * kFilterMaxChannels - kFilterState[0]);
  CascadeAll(j);
  for (int k = 0; k < 4; ++k)
    for (uint32_t c = 0; c < j.channels; ++c) {
      uint32_t u;
      std::memcpy(&u, &j.state[k][c], 4);
      u = __builtin_bswap32(u);
      std::memcpy(o + kFilterState[k] + 4 * c, &u, 4);
    }
  return true;
#else
  return false;
#endif
}
#endif  // MP3_FILTER_TEST

}  // namespace mpayne3::filter
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
