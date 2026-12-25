// MPayne3-nx (2026-12-04): the audio mixer's peak limiter, sub_82C26BF8: its 21-sample window maxima at once (exact).
//
// THE GAME
//   sub_82C26BF8 is the mixer's peak limiter (about 9 % of the mixer thread's running samples in the hotel, 7 % in
//   moving play; half of them in the window below: docs/MPayne3-notes.md, "The machine copies, first round"). On its
//   scalar path (the byte at +32 of r4 set; the game's) it runs, for each enabled channel (r24 samples of
//   channel-planar input at r30), for every sample i:
//     f0 = |x[i]|; then for each e in x[i-20 .. i-1], in that order: d = fsubs(f0, |e|); f0 = d >= 0 ? f0 : |e|
//   (x[-20 .. -1] is the channel's 20-sample history at r31 + 4*r29, the rest the input), and the envelope and the
//   gain then take f0. The output goes to a scratch buffer (r22) that a memmove copies back after the channel, after
//   a first memmove has put the input's last 20 samples into the history.
//
// THE CHANGE
//   The window maximum for every i is computed before the channel's sample loop; the loop takes f0 from it and skips
//   its window loops. Exact:
//     - every value is non-negative (fabs), and for two such values d = fsubs(a, b) >= 0 exactly when a >= b: the
//       difference of two singles is a multiple of 2^-149, so it is never rounded to zero unless they are equal (the
//       loop runs with flush off, ctx.fpscr.disableFlushMode), and rounding keeps its sign. So f0 ends as the
//       window's largest value whatever the order; equal values have equal bits (no -0 after fabs). Infinity too:
//       inf - inf is a NaN, which selects the other operand, the same infinity.
//     - a non-negative single orders as its bit pattern, so the maximum is taken on the 32-bit patterns (NEON umax),
//       and the chosen pattern becomes the double register as the loop's lfs makes it
//       (rex::ppc::SingleToDoubleAnyMode).
//     - a NaN in the window makes the loop's result depend on the order: a NaN anywhere in the channel's history or
//       input declines the whole channel, which then runs the original loops.
//     - the window is read before the loop's stores: declined when the scratch output overlaps the input or the
//       history, when the count is 0 or above kLimiterMaxN, or when a range crosses 0xE0000000 (the physical
//       mirror's host offset).
//   What the window loops leave in their scratch registers is not reproduced: f1-f10 are written again by every
//   sample's gain step; r6-r11 and ctr are volatile registers no caller reads, and the memmove copies and the
//   critical-section call after the channel loop write over them before the function returns.
//
// THE KEYS
//   mpayne3_limiter_window_max (true; exact) and mpayne3_limiter_window_verify (false: compute the original order for
//   every sample too, compare, and log the first mismatches and a count every 60 s). In-run A/B 989: its off half runs
//   the original loops. app/src/mpayne3_audio.cpp defines them.
//
// HOW IT GETS INTO THE COPY
//   app/generated is not in the repository (it is the recompiled game). tools/mp3_patch_limiter.py, the last step of
//   tools/post_codegen.py, adds four lines marked MP3-PATCH to app/generated/hot/n_82C26BF8.h (the bulk copy of
//   tools/localize_native.py); the log's "[mpayne3_limiter]" line at the first call says the patched copy runs.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>
#include <cstring>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "cpu/hot/mp3_silence.h"

namespace mpayne3::audio {

// The game's frames are 256 samples; more is declined (logged once).
constexpr uint32_t kLimiterMaxN = 512;

enum LimiterNote : int {
  kLimiterUsed = 0,       // the first channel taken this way
  kLimiterCount = 1,      // 0 samples, or more than kLimiterMaxN
  kLimiterRange = 2,      // a range crosses 0xE0000000 or the end of the address space
  kLimiterOverlap = 3,    // the scratch output overlaps the input or the history
  kLimiterNaN = 4,        // a NaN in the history or the input
};

// app/src/mpayne3_audio.cpp: the key (and the in-run A/B 989), the log, the verify key and its check.
bool LimiterWindowOn();
bool LimiterWindowVerifyOn();
void LimiterWindowNote(int what, uint32_t n);
void LimiterWindowVerify(const uint8_t* hist, const uint8_t* in, uint32_t n, const uint32_t* m);

// dst[j] = max(x[j], y[j]) for j < count. dst may be x, and y may run ahead of dst (y = dst + k, k > 0): each step
// loads before it stores, and a later step reads only what no earlier step wrote.
inline void LimiterMaxOf(uint32_t* dst, const uint32_t* x, const uint32_t* y, uint32_t count) {
  uint32_t j = 0;
#if defined(__aarch64__)
  for (; j + 4 <= count; j += 4) vst1q_u32(dst + j, vmaxq_u32(vld1q_u32(x + j), vld1q_u32(y + j)));
#endif
  for (; j < count; ++j) dst[j] = x[j] > y[j] ? x[j] : y[j];
}

// |v| of count big-endian singles at p as bit patterns into dst; returns the largest pattern (above 0x7F800000: a NaN).
inline uint32_t LimiterAbsBits(const uint8_t* p, uint32_t count, uint32_t* dst) {
  uint32_t j = 0;
  uint32_t top = 0;
#if defined(__aarch64__)
  uint32x4_t vtop = vdupq_n_u32(0);
  const uint32x4_t mask = vdupq_n_u32(0x7FFFFFFFu);
  for (; j + 4 <= count; j += 4) {
    const uint32x4_t v = vandq_u32(vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 4 * j))), mask);
    vst1q_u32(dst + j, v);
    vtop = vmaxq_u32(vtop, v);
  }
  top = vmaxvq_u32(vtop);
#endif
  for (; j < count; ++j) {
    uint32_t w;
    std::memcpy(&w, p + 4 * j, 4);
    const uint32_t v = __builtin_bswap32(w) & 0x7FFFFFFFu;
    dst[j] = v;
    top = v > top ? v : top;
  }
  return top;
}

// m[i] = the largest |x| of x[i-20 .. i] for i < n (hist: the 20 samples before the input, in: n samples; both
// big-endian singles, host pointers), as bit patterns. False (m not written) when one of them is a NaN.
// Window maxima by doubling: windows of 2, 4, 8 and 16, then [i, i+15] + [i+16, i+19] + [i+20] over a = |x| shifted
// by 20. The bounds below read only entries each pass has made.
inline bool LimiterWindowMax(const uint8_t* hist, const uint8_t* in, uint32_t n, uint32_t* m) {
  alignas(16) uint32_t a[kLimiterMaxN + 20];
  alignas(16) uint32_t b[kLimiterMaxN + 20];
  alignas(16) uint32_t c[kLimiterMaxN + 20];
  const uint32_t len = n + 20;
  const uint32_t top_h = LimiterAbsBits(hist, 20, a);
  const uint32_t top_i = LimiterAbsBits(in, n, a + 20);
  if (top_h > 0x7F800000u || top_i > 0x7F800000u) return false;
  LimiterMaxOf(b, a, a + 1, len - 1);   // b[j]: [j, j+1], made for j < len-1
  LimiterMaxOf(b, b, b + 2, len - 3);   // b[j]: [j, j+3], for j < len-3
  LimiterMaxOf(c, b, b + 4, len - 7);   // c[j]: [j, j+7], for j < len-7
  LimiterMaxOf(c, c, c + 8, len - 15);  // c[j]: [j, j+15], for j < len-15 = n+5
  LimiterMaxOf(m, c, b + 16, n);        // [i, i+15] and [i+16, i+19]: b[i+16] for i+16 < len-3
  LimiterMaxOf(m, m, a + 20, n);        // and [i+20], the sample itself
  return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// MPayne3-nx (2026-12-05): the reverb's matrix products, sub_82C28858 (exact; tools/mp3_patch_reverb.py)
//
// THE GAME
//   sub_82C28858 is the mixer's reverb (about a third of the mixer thread's running samples in runs SH_new1/2). Its first
//   inner loop (loc_82C28D08, two passes of four delay lines) takes, for each delay line, the vector x of four samples
//   at the line's position and makes the four dot products of x with the rows v63, v60, v61, v59 of a 4x4 matrix
//   (vmsum4fp128: the copy's simde_mm_dp_ps(row, x, 0xFF), each splatted), then puts them into one vector with two
//   vperm128 (controls v6 and v7, constants the function stores on its stack and loads before its channel loop) and a
//   vmrghw128: guest words [x.v59, x.v60, x.v61, x.v63]. That vector times the gains feeds the line back.
//
// THE CHANGE
//   The four products are made at once: m_r = row r * x (four multiplies), then three pairwise adds,
//   hadd(hadd(m63, m61), hadd(m60, m59)) = host lanes [x.v63, x.v61, x.v60, x.v59], which is the merge's result (host
//   lane i is guest word 3 - i). Exact: on AArch64 dp_ps(row, x, 0xFF) is vmulq_f32 then vaddvq_f32, whose sum is
//   (p0 + p1) + (p2 + p3); simde_mm_hadd_ps is vpaddq_f32, [a0 + a1, a2 + a3, b0 + b1, b2 + b3], so the second hadd adds
//   the same two partial sums of the same products, in the same flush mode (IEEE addition is commutative). On x86 with
//   SSE4.1 and SSE3 native (DPPS adds (p0 + p1) + (p2 + p3) too; HADDPS is the pairwise add) the same holds; elsewhere
//   the change is off. The splat of x.v63 (v58, which the loop also stores) is lane 0 of the result. The other
//   splats and the two permutes' outputs are left unwritten: each is read only by the permutes and the merge the change
//   replaces, and written again before any other read (the registers are the copy's locals; none goes back to the
//   context). Declined (the original statements run) when v6 or v7 do not hold the two controls' selecting words.
//
// THE KEYS
//   mpayne3_reverb_dots (true; exact) and mpayne3_reverb_dots_verify (false: also run the original statements for each
//   delay line, compare the bits, log the first mismatches and a count every 60 s). In-run A/B 992: its off half runs
//   the original statements. app/src/mpayne3_audio.cpp defines them.
bool ReverbDotsOn();
bool ReverbDotsVerifyOn();
void ReverbDotsNote(bool taken);
void ReverbDotsVerifyFlush();  // logs and clears g_reverb_tally (cold; app/src/mpayne3_audio.cpp)

// mpayne3_reverb_dots_verify's tally, filled by ReverbDotsVerify inside the delay-line loop without a call (a call there
// would make GCC keep the loop's vectors on the stack in the change's loop: 128-bit registers do not survive one) and
// emptied by ReverbDotsPrepare before each pass. The mixer's thread alone runs the reverb; a plain global.
struct ReverbVerifyTally {
  uint32_t compared;
  uint32_t differ;
  uint32_t want[8];  // the first mismatch since the last flush: the original statements' merge and v58,
  uint32_t got[8];   // and the products at once
};
inline ReverbVerifyTally g_reverb_tally{};

// The two permute controls' selecting words, host lanes 3 and 2 (guest words 0 and 1): v6 takes guest word 1 of its
// first source and word 3 of its second, v7 word 0 of its first and word 2 of its second.
inline bool ReverbPermsOk(const uint32_t* v6, const uint32_t* v7) {
  return v6[3] == 0x04050607u && v6[2] == 0x1C1D1E1Fu && v7[3] == 0x00010203u && v7[2] == 0x18191A1Bu;
}

#if defined(__aarch64__) || (defined(SIMDE_X86_SSE4_1_NATIVE) && defined(SIMDE_X86_SSE3_NATIVE))
inline constexpr bool kReverbDotsExact = true;
#else
inline constexpr bool kReverbDotsExact = false;
#endif

// Called by the patched copy at loc_82C28CF0, before each pass of the delay-line loop: 0 the original statements, 1 the
// products at once, 2 the products at once and the check.
inline int ReverbDotsPrepare(const uint32_t* v6, const uint32_t* v7) {
  if (!kReverbDotsExact || !ReverbDotsOn()) return 0;
  const bool ok = ReverbPermsOk(v6, v7);
  ReverbDotsNote(ok);
  if (!ok) return 0;
  if (!ReverbDotsVerifyOn()) return 1;
  if (g_reverb_tally.compared != 0) ReverbDotsVerifyFlush();
  return 2;
}

#if defined(SIMDE_X86_SSE4_1_H) && defined(SIMDE_X86_SSE3_H)
// The four products at once (host lanes [x.r63, x.r61, x.r60, x.r59]).
inline simde__m128 ReverbDots(simde__m128 r63, simde__m128 r61, simde__m128 r60, simde__m128 r59, simde__m128 x) {
  return simde_mm_hadd_ps(simde_mm_hadd_ps(simde_mm_mul_ps(r63, x), simde_mm_mul_ps(r61, x)),
                          simde_mm_hadd_ps(simde_mm_mul_ps(r60, x), simde_mm_mul_ps(r59, x)));
}

// mpayne3_reverb_dots_verify: the block's original statements (four dp_ps, the two permutes, the merge) against d, bit
// for bit, into g_reverb_tally (no call).
template <class Perm>
inline void ReverbDotsVerify(simde__m128 r63, simde__m128 r61, simde__m128 r60, simde__m128 r59, simde__m128 x,
                             simde__m128i c6, simde__m128i c7, simde__m128 d, Perm perm) {
  const simde__m128 s63 = simde_mm_dp_ps(r63, x, 0xFF), s60 = simde_mm_dp_ps(r60, x, 0xFF);
  const simde__m128 s61 = simde_mm_dp_ps(r61, x, 0xFF), s59 = simde_mm_dp_ps(r59, x, 0xFF);
  const simde__m128i p1 = perm(simde_mm_castps_si128(s60), simde_mm_castps_si128(s63), c6);
  const simde__m128i p2 = perm(simde_mm_castps_si128(s59), simde_mm_castps_si128(s61), c7);
  const simde__m128i want_m = simde_mm_unpackhi_epi32(p1, p2), want_s = simde_mm_castps_si128(s63);
  const simde__m128i got_m = simde_mm_castps_si128(d), got_s = simde_mm_castps_si128(simde_mm_shuffle_ps(d, d, 0x00));
  const simde__m128i diff = simde_mm_or_si128(simde_mm_xor_si128(want_m, got_m), simde_mm_xor_si128(want_s, got_s));
  ReverbVerifyTally& t = g_reverb_tally;
  t.compared++;
  if (simde_mm_movemask_epi8(simde_mm_cmpeq_epi32(diff, simde_mm_setzero_si128())) != 0xFFFF) [[unlikely]] {
    if (t.differ++ == 0) {
      simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(t.want), want_m);
      simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(t.want + 4), want_s);
      simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(t.got), got_m);
      simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(t.got + 4), got_s);
    }
  }
}
#endif

inline bool LimiterRangeOk(uint32_t ea, uint32_t bytes) {
  const uint64_t end = uint64_t(ea) + bytes;
  return end <= 0x100000000ull && (end <= 0xE0000000ull || ea >= 0xE0000000u);
}

inline bool LimiterOverlap(uint32_t a, uint32_t alen, uint32_t b, uint32_t blen) {
  return uint64_t(a) < uint64_t(b) + blen && uint64_t(b) < uint64_t(a) + alen;
}

// Called by the patched copy at the start of each enabled channel's sample loop (hist = r31 + 4*r29, in = r30,
// out = r22, n = r24). True: m holds the window maxima and the sample loop takes them.
inline bool LimiterWindowPrepare(uint8_t* base, uint32_t hist, uint32_t in, uint32_t out, uint32_t n, uint32_t* m) {
  if (!LimiterWindowOn()) return false;
  if (n == 0 || n > kLimiterMaxN) [[unlikely]] {
    LimiterWindowNote(kLimiterCount, n);
    return false;
  }
  if (!LimiterRangeOk(hist, 80) || !LimiterRangeOk(in, 4 * n)) [[unlikely]] {
    LimiterWindowNote(kLimiterRange, n);
    return false;
  }
  if (LimiterOverlap(out, 4 * n, in, 4 * n) || LimiterOverlap(out, 4 * n, hist, 80)) [[unlikely]] {
    LimiterWindowNote(kLimiterOverlap, n);
    return false;
  }
#if defined(REX_PHYS_HOST_OFFSET)
  const uint8_t* hp = base + hist + REX_PHYS_HOST_OFFSET(hist);
  const uint8_t* ip = base + in + REX_PHYS_HOST_OFFSET(in);
#else
  const uint8_t* hp = base + hist;
  const uint8_t* ip = base + in;
#endif
  if (!LimiterWindowMax(hp, ip, n, m)) [[unlikely]] {
    LimiterWindowNote(kLimiterNaN, n);
    return false;
  }
  if (LimiterWindowVerifyOn()) [[unlikely]] LimiterWindowVerify(hp, ip, n, m);
  LimiterWindowNote(kLimiterUsed, n);
  return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// MPayne3-nx (2026-12-15): the mixer's 5.1 voice mix, sub_82FCD0E0 (exact; tools/mp3_patch_voicemix.py)
//
// THE GAME
//   sub_82FCD0E0 mixes one mono voice into a buffer of interleaved 5.1 frames with a gain ramp per channel: the largest
//   function of the mixer thread in the later chapters (25-27 % of it, about 12.5 % of a core in the nightclub and
//   s_nyc2: docs/MPayne3-notes.md). Its main loop (loc_82FCD378; the buffer 16-byte aligned) takes four samples s0-s3
//   and six vectors of the buffer a pass. With G0, G13, G12 the gains of the three kinds of vector (v0, v13, v12) and
//   S61, S62, S63 their steps:
//     d0 = s0 * G0 + d0        d1 = [s0 s0 s1 s1] * G13 + d1        d2 = s1 * G12 + d2        then G += S
//     d3 = s2 * G0 + d3        d4 = [s2 s2 s3 s3] * G13 + d4        d5 = s3 * G12 + d5        then G += S
//   (r28 = 0, the buffer's first voice: the products alone, without the d terms.)
//
// THE CHANGE
//   The same operations on the same values in the same order, with the vectors in memory order (a float's own bytes
//   reversed once, rev32, in place of the whole vector's table permute), the stores' alignment masks and page checks
//   gone (the range is checked once, its pages' cards marked after the stores), and no registers kept for the other
//   form. Exact:
//     - vmaddfp is one fused multiply-add on AArch64 (REX_VMADDFP with REX_VMX_FUSED_MADD) and a multiply then an add
//       without it: the same macro's operations here, lane by lane; the flush mode is the function's (on).
//     - the product's operands are the other way round (the gain first): only two NaNs at once could tell, and a gain
//       cannot be one (all gains and steps finite, checked; a finite ramp can reach an infinity but not a NaN).
//     - the samples may not overlap the buffer (checked, by the physical address too), so the order of the loads and
//       stores of a pass does not matter.
//     - declined: a range across 0xE0000000 (the host offset there) or the address space's end, more than
//       kVoiceMixMaxGroups passes, a buffer not 16-byte aligned.
//   Not reproduced: the loop's scratch registers (v5-v11, v32-v42, v55, v56, v59, v60, ea, cr6), each written again
//   before any read; the copy does not write them back. v3 and v4, which it does, end as the last pass leaves them.
//
// THE KEYS
//   mpayne3_voice_mix (true; exact) and mpayne3_voice_mix_verify (false: mix into a copy of the buffer natively, let the
//   original loop run, compare the buffer, the gains and the samples' end; a count every 60 s). In-run A/B 997: its off
//   half runs the original loop. app/src/mpayne3_audio.cpp defines them.
constexpr uint32_t kVoiceMixMaxGroups = 512;  // 2,048 samples; the game's frames are 256

bool VoiceMixOn();
bool VoiceMixVerifyOn();
void VoiceMixNote(int what, uint32_t groups);  // 0 taken, 1 a range, 2 an overlap, 3 the count, 4 a gain not finite
// The verify mode: before the loop (a copy of the buffer mixed natively), and after the original loop (compare).
void VoiceMixVerifyBegin(const uint8_t* dst, const uint8_t* src, uint32_t groups, bool add, const void* v0,
                         const void* v13, const void* v12, const void* v61, const void* v62, const void* v63);
void VoiceMixVerifyEnd(const uint8_t* dst, const void* v0, const void* v13, const void* v12);

#if defined(__aarch64__)
// A register image (guest word 0 in host lane 3) as a vector in memory order, and back.
inline float32x4_t VoiceMixFrom(const void* reg) {
  const float32x4_t r = vrev64q_f32(vld1q_f32(static_cast<const float*>(reg)));
  return vextq_f32(r, r, 2);
}
inline void VoiceMixTo(void* reg, float32x4_t v) {
  const float32x4_t r = vrev64q_f32(v);
  vst1q_f32(static_cast<float*>(reg), vextq_f32(r, r, 2));
}

template <bool Add>
inline void VoiceMixLoop(uint8_t* d, const uint8_t* p, uint32_t groups, float32x4_t& g0, float32x4_t& g13,
                         float32x4_t& g12, const float32x4_t s61, const float32x4_t s62, const float32x4_t s63,
                         [[maybe_unused]] float32x4_t& last_s, [[maybe_unused]] float32x4_t& last_e5) {
  const auto load = [](const uint8_t* at) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(at))); };
  const auto store = [](uint8_t* at, float32x4_t v) { vst1q_u8(at, vrev32q_u8(vreinterpretq_u8_f32(v))); };
  float32x4_t a = g0, b = g13, c = g12;
  do {
    const float32x4_t s = load(p);
    const float32x4_t lo = vzip1q_f32(s, s), hi = vzip2q_f32(s, s);
    float32x4_t d0, d1, d2, d3, d4, d5;
    const float32x4_t a1 = vaddq_f32(a, s61), b1 = vaddq_f32(b, s62), c1 = vaddq_f32(c, s63);
    if constexpr (Add) {
      const float32x4_t e0 = load(d), e1 = load(d + 16), e2 = load(d + 32);
      const float32x4_t e3 = load(d + 48), e4 = load(d + 64), e5 = load(d + 80);
      last_s = s;
      last_e5 = e5;
#if defined(REX_VMX_FUSED_MADD)
      d0 = vfmaq_laneq_f32(e0, a, s, 0);
      d1 = vfmaq_f32(e1, lo, b);
      d2 = vfmaq_laneq_f32(e2, c, s, 1);
      d3 = vfmaq_laneq_f32(e3, a1, s, 2);
      d4 = vfmaq_f32(e4, hi, b1);
      d5 = vfmaq_laneq_f32(e5, c1, s, 3);
#else
      d0 = vaddq_f32(vmulq_laneq_f32(a, s, 0), e0);
      d1 = vaddq_f32(vmulq_f32(lo, b), e1);
      d2 = vaddq_f32(vmulq_laneq_f32(c, s, 1), e2);
      d3 = vaddq_f32(vmulq_laneq_f32(a1, s, 2), e3);
      d4 = vaddq_f32(vmulq_f32(hi, b1), e4);
      d5 = vaddq_f32(vmulq_laneq_f32(c1, s, 3), e5);
#endif
    } else {
      d0 = vmulq_laneq_f32(a, s, 0);
      d1 = vmulq_f32(lo, b);
      d2 = vmulq_laneq_f32(c, s, 1);
      d3 = vmulq_laneq_f32(a1, s, 2);
      d4 = vmulq_f32(hi, b1);
      d5 = vmulq_laneq_f32(c1, s, 3);
    }
    a = vaddq_f32(a1, s61);
    b = vaddq_f32(b1, s62);
    c = vaddq_f32(c1, s63);
    store(d, d0);
    store(d + 16, d1);
    store(d + 32, d2);
    store(d + 48, d3);
    store(d + 64, d4);
    store(d + 80, d5);
    d += 96;
    p += 16;
  } while (--groups != 0);
  g0 = a;
  g13 = b;
  g12 = c;
}

// The largest of the gains and steps without its sign, as bits: 0 when all are 0, 0x7F800000 or more when one is an
// infinity or a NaN.
inline uint32_t VoiceMixTop(float32x4_t a, float32x4_t b, float32x4_t c, float32x4_t d, float32x4_t e, float32x4_t f) {
  const auto m = [](float32x4_t v) { return vreinterpretq_u32_f32(vabsq_f32(v)); };
  return vmaxvq_u32(vmaxq_u32(vmaxq_u32(vmaxq_u32(m(a), m(b)), vmaxq_u32(m(c), m(d))), vmaxq_u32(m(e), m(f))));
}
// MPayne3-nx (2026-12-15): a mix that adds 0 to every sample (app/src/cpu/hot/mp3_silence.h), 'top' the gains' top.
inline bool VoiceMixSilent(uint32_t top, bool add, const uint8_t* src, uint32_t groups) {
  return top == 0 && add && ::mpayne3::silence::Finite(src, 16 * groups);
}
#endif  // __aarch64__

inline uint32_t VoiceMixPhys(uint32_t ea) { return ea >= 0xA0000000u ? ea & 0x1FFFFFFFu : ea; }

// Called by the patched copy at the entry of the main loop (loc_82FCD378). True: the loop's passes are done and v0,
// v13 and v12 hold the gains after them; the caller advances r11 and r4, marks the cards and goes past the loop.
[[gnu::always_inline]] inline bool VoiceMix([[maybe_unused]] uint8_t* base, [[maybe_unused]] uint32_t dst, [[maybe_unused]] uint32_t src,
                     [[maybe_unused]] uint32_t groups, [[maybe_unused]] bool add, [[maybe_unused]] void* v0,
                     [[maybe_unused]] void* v13, [[maybe_unused]] void* v12, [[maybe_unused]] const void* v61,
                     [[maybe_unused]] const void* v62, [[maybe_unused]] const void* v63, [[maybe_unused]] void* v3,
                     [[maybe_unused]] void* v4, [[maybe_unused]] bool* verifying) {
#if defined(__aarch64__)
  if (!VoiceMixOn()) return false;
  if (groups == 0 || groups > kVoiceMixMaxGroups || (dst & 15u) != 0) [[unlikely]] {
    VoiceMixNote(3, groups);
    return false;
  }
  const uint32_t dlen = 96 * groups, slen = 16 * groups;
  if (!LimiterRangeOk(dst, dlen) || !LimiterRangeOk(src, slen)) [[unlikely]] {
    VoiceMixNote(1, groups);
    return false;
  }
  if (LimiterOverlap(dst, dlen, src, slen) || LimiterOverlap(VoiceMixPhys(dst), dlen, VoiceMixPhys(src), slen))
      [[unlikely]] {
    VoiceMixNote(2, groups);
    return false;
  }
  float32x4_t g0 = VoiceMixFrom(v0), g13 = VoiceMixFrom(v13), g12 = VoiceMixFrom(v12);
  const float32x4_t s61 = VoiceMixFrom(v61), s62 = VoiceMixFrom(v62), s63 = VoiceMixFrom(v63);
  const uint32_t top = VoiceMixTop(g0, g13, g12, s61, s62, s63);
  if (top >= 0x7F800000u) [[unlikely]] {
    VoiceMixNote(4, groups);
    return false;
  }
#if defined(REX_PHYS_HOST_OFFSET)
  uint8_t* d = base + dst + REX_PHYS_HOST_OFFSET(dst);
  const uint8_t* p = base + src + REX_PHYS_HOST_OFFSET(src);
#else
  uint8_t* d = base + dst;
  const uint8_t* p = base + src;
#endif
  VoiceMixNote(0, groups);
  if (VoiceMixVerifyOn()) [[unlikely]] {
    alignas(16) float t[6][4];  // copies: the registers' own addresses stay in the inlined function
    VoiceMixTo(t[0], g0);
    VoiceMixTo(t[1], g13);
    VoiceMixTo(t[2], g12);
    VoiceMixTo(t[3], s61);
    VoiceMixTo(t[4], s62);
    VoiceMixTo(t[5], s63);
    VoiceMixVerifyBegin(d, p, groups, add, t[0], t[1], t[2], t[3], t[4], t[5]);
    *verifying = true;
    return false;
  }
  if (::mpayne3::silence::On()) {
    const bool silent = VoiceMixSilent(top, add, p, groups);
    ::mpayne3::silence::Note(::mpayne3::silence::kMix, silent);
    if (silent) {  // the gains through one addition; v3 and v4 (volatile, read by nobody after the loop) stay
      VoiceMixTo(v0, vaddq_f32(g0, s61));
      VoiceMixTo(v13, vaddq_f32(g13, s62));
      VoiceMixTo(v12, vaddq_f32(g12, s63));
      return true;
    }
  }
  float32x4_t last_s = g0, last_e5 = g0;
  if (add) {
    VoiceMixLoop<true>(d, p, groups, g0, g13, g12, s61, s62, s63, last_s, last_e5);
    VoiceMixTo(v3, last_e5);  // the copy writes v3 and v4 back to the context: as the last pass leaves them
    vst1q_f32(static_cast<float*>(v4), vdupq_laneq_f32(last_s, 3));
  } else {
    VoiceMixLoop<false>(d, p, groups, g0, g13, g12, s61, s62, s63, last_s, last_e5);
  }
  VoiceMixTo(v0, g0);
  VoiceMixTo(v13, g13);
  VoiceMixTo(v12, g12);
  return true;
#else
  return false;
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// MPayne3-nx (2026-12-15): the mixer's resampler, sub_82FF0F10 (exact; tools/mp3_patch_resample.py)
//
// THE GAME
//   sub_82FF0F10 turns a voice's 16-bit samples into floats at another rate: a 32.32 phase p starts at the caller's
//   fraction and moves by a step for every output; output k is x0 + f * (x1 - x0) with x0 = src[p >> 32] / 2^15,
//   x1 = src[(p >> 32) + 1] / 2^15 and f = (the phase's low word >> 1) / 2^31, one fused multiply-add. It is most of
//   sub_82FF1360 (3.5 % of a core in the later chapters). Each sample pair is fetched with two lvlx (four loads, two
//   table permutes) and shifted into a vector of eight; sixteen outputs a pass, then fours, then ones.
//
// THE CHANGE
//   The sixteens and the fours in one loop of four outputs: each pair is one 32-bit load into a lane, then the same
//   conversions, difference and fused multiply-add on the same values. The fraction's words are the phase's low words
//   (the game keeps them in vectors beside the phase: the same sums modulo 2^32). The ones after it stay as they are.
//   Declined: a step or a phase outside [0, 2^40), more than kResampleMaxGroups groups, an odd source address, ranges
//   across 0xE0000000 or the samples overlapping the output.
//   Not reproduced: the loops' scratch registers (all volatile: the function saves none of them) and their prefetches'
//   exact places.
//
// THE KEYS
//   mpayne3_resample (true; exact) and mpayne3_resample_verify (false: resample into a buffer natively, let the
//   original loops run, compare the output, the phase, the source and the fractions). In-run A/B 998: its off half
//   runs the original loops. app/src/mpayne3_audio.cpp defines them.
constexpr uint32_t kResampleMaxGroups = 512;

bool ResampleOn();
bool ResampleVerifyOn();
void ResampleNote(int what, uint32_t groups);  // 0 taken, 1 a range, 2 an overlap, 3 the count, the phase or the step
void ResampleVerifyBegin(const uint8_t* src, uint32_t groups, uint64_t phase, uint64_t step, uint64_t src_reg);
void ResampleVerifyEnd(const uint8_t* dst, uint64_t phase, uint64_t src_reg, const void* v0);

#if defined(__aarch64__)
// groups * 4 outputs from phase p on. The phase after them comes back, its low words for the next four in frac.
inline uint64_t ResampleLoop(uint8_t* d, const uint8_t* src, uint32_t groups, uint64_t p, const uint64_t step,
                             uint32x4_t& frac) {
  const uint32_t lo = uint32_t(p), st = uint32_t(step);
  const uint32_t f0[4] = {lo, lo + st, lo + 2 * st, lo + 3 * st};
  uint32x4_t f = vld1q_u32(f0);
  const uint32x4_t f4 = vdupq_n_u32(4 * st);
  const auto at = [src](uint64_t q) { return reinterpret_cast<const uint32_t*>(src + 2 * (q >> 32)); };
  do {
    uint32x4_t w = vdupq_n_u32(0);
    w = vld1q_lane_u32(at(p), w, 0);
    p += step;
    w = vld1q_lane_u32(at(p), w, 1);
    p += step;
    w = vld1q_lane_u32(at(p), w, 2);
    p += step;
    w = vld1q_lane_u32(at(p), w, 3);
    p += step;
    const int32x4_t x = vreinterpretq_s32_u8(vrev16q_u8(vreinterpretq_u8_u32(w)));  // low half x0, high half x1
    const float32x4_t x0 = vcvtq_n_f32_s32(vshrq_n_s32(vshlq_n_s32(x, 16), 16), 15);
    const float32x4_t x1 = vcvtq_n_f32_s32(vshrq_n_s32(x, 16), 15);
    const float32x4_t t = vcvtq_n_f32_u32(vshrq_n_u32(f, 1), 31);
    f = vaddq_u32(f, f4);
#if defined(REX_VMX_FUSED_MADD)
    const float32x4_t y = vfmaq_f32(x0, vsubq_f32(x1, x0), t);
#else
    const float32x4_t y = vaddq_f32(vmulq_f32(vsubq_f32(x1, x0), t), x0);
#endif
    vst1q_u8(d, vrev32q_u8(vreinterpretq_u8_f32(y)));
    d += 16;
  } while (--groups != 0);
  frac = f;
  return p;
}
#endif  // __aarch64__

// Called by the patched copies before the loop of sixteens (flush mode on, as in the loops). True: groups * 4 outputs
// are written; phase (r3), src_reg (r31) and v0 hold what the loops leave; the caller advances r4 and marks the cards.
[[gnu::always_inline]] inline bool Resample([[maybe_unused]] uint8_t* base, [[maybe_unused]] uint32_t dst, [[maybe_unused]] uint32_t groups,
                     [[maybe_unused]] uint64_t* phase, [[maybe_unused]] uint64_t step,
                     [[maybe_unused]] uint64_t* src_reg, [[maybe_unused]] void* v0, [[maybe_unused]] bool* verifying) {
#if defined(__aarch64__)
  if (groups == 0 || !ResampleOn()) return false;
  const uint64_t p = *phase;
  const uint32_t src = uint32_t(*src_reg);
  if (groups > kResampleMaxGroups || (step >> 40) != 0 || (p >> 40) != 0 || (src & 1) != 0) [[unlikely]] {
    ResampleNote(3, groups);
    return false;
  }
  const uint64_t first = 2 * (p >> 32), last = 2 * ((p + (4 * uint64_t(groups) - 1) * step) >> 32) + 4;
  const uint32_t dlen = 16 * groups;
  if (src + last > 0xFFFFFFFFull || !LimiterRangeOk(dst, dlen) ||
      !LimiterRangeOk(uint32_t(src + first), uint32_t(last - first))) [[unlikely]] {
    ResampleNote(1, groups);
    return false;
  }
  if (LimiterOverlap(dst, dlen, uint32_t(src + first), uint32_t(last - first)) ||
      LimiterOverlap(VoiceMixPhys(dst), dlen, VoiceMixPhys(uint32_t(src + first)), uint32_t(last - first)))
      [[unlikely]] {
    ResampleNote(2, groups);
    return false;
  }
#if defined(REX_PHYS_HOST_OFFSET)
  uint8_t* d = base + dst + REX_PHYS_HOST_OFFSET(dst);
  const uint8_t* x = base + src + REX_PHYS_HOST_OFFSET(uint32_t(src + first));
#else
  uint8_t* d = base + dst;
  const uint8_t* x = base + src;
#endif
  ResampleNote(0, groups);
  if (ResampleVerifyOn()) [[unlikely]] {
    ResampleVerifyBegin(x, groups, p, step, *src_reg);
    *verifying = true;
    return false;
  }
  uint32x4_t frac;
  const uint64_t q = ResampleLoop(d, x, groups, p, step, frac);
  *phase = q & 0xFFFFFFFFull;
  *src_reg += 2 * (q >> 32);
  VoiceMixTo(v0, vreinterpretq_f32_u32(frac));
  return true;
#else
  return false;
#endif
}

// ---------------------------------------------------------------------------------------------------------------------
// MPayne3-nx (2026-12-15): the reverb's channel, sub_82C28858 (exact; tools/mp3_patch_reverb_channel.py)
//
// THE GAME
//   For each enabled channel the reverb (7-10 % of a core in the later chapters) runs n samples (256) four at a time
//   through eight delay lines, then through four all-pass lines. Line j, with x the four samples at its position:
//     m = [x.v59 x.v60 x.v61 x.v63]   y = in * v13 + (m * v12 + v62 * s_j)   line[pos] = y   s_j = x.v63   sum += x
//   and pos = (pos + 4) % length, with every table pointer, position and length read from memory again (and a division)
//   for each line and each four samples. Then, with t = sum, for the all-pass lines of 556, 440, 340 and 224 samples:
//     y = line[pos]   line[pos] = y * v8 + t   t = y - t
//   and out = t * v5 + out * v50 (in and out are the same samples).
//
// THE CHANGE
//   No line reads what another one writes, and s_j is only its own line's: each line is run over all n samples at once
//   (its position, length and s_j in registers, the wrap a comparison between stretches), the sums and t kept in an
//   array between the lines. The same operations on the same values in the same order for every value; the dot products
//   as in mpayne3_reverb_dots above. Declined (the original statements run): n not a multiple of 32 or above 256, in not
//   the same address as out, a buffer not 16-byte aligned, a position not a multiple of four or not below its length, a
//   range across 0xE0000000, or any two of the ranges it reads or writes overlapping (by the physical address; checked
//   again only when an address changes).
//   Not reproduced: the scratch on the guest stack and in the volatile registers, and the prefetches' exact places. Two
//   NaNs at once in one operation may come out as the other one's payload.
//
// THE KEYS
//   mpayne3_reverb_channel (true; exact) and mpayne3_reverb_channel_verify (false: run on copies of the lines, let the
//   original run, compare every line, position, state and sample). In-run A/B 999: its off half runs the original
//   statements. app/src/mpayne3_audio.cpp defines them.
constexpr uint32_t kReverbMaxSamples = 256;
constexpr uint32_t kReverbAllPass[4] = {556, 440, 340, 224};
constexpr uint32_t kReverbMaxLine = 4096;

bool ReverbChannelOn();
bool ReverbChannelVerifyOn();
void ReverbChannelNote(int what, uint32_t n);  // 0 taken, 1 the ranges, 2 the sizes and positions

#if defined(__aarch64__)
struct ReverbChannelJob {
  uint8_t* line[8];
  uint32_t len[8], pos[8];
  uint8_t* all[4];
  uint32_t all_pos[4];
  uint8_t* io;
  uint32_t n;
  float32x4_t v62, v63, v61, v60, v59, v12, v13, v8, v5, v50;  // in memory order
  float state[8];
};
// What the guest holds of a channel besides the lines: where the positions and the states go back to.
struct ReverbChannelPlace {
  uint8_t *pos, *all_pos, *state;
};

// The channel's n samples. The positions and states after them are left in the job.
[[gnu::hot, gnu::noinline]] inline void ReverbChannelRun(ReverbChannelJob& j) {
  const auto load = [](const uint8_t* at) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(at))); };
  const auto store = [](uint8_t* at, float32x4_t v) { vst1q_u8(at, vrev32q_u8(vreinterpretq_u8_f32(v))); };
  alignas(16) float in[kReverbMaxSamples], t[kReverbMaxSamples];
  const uint32_t n = j.n;
  for (uint32_t i = 0; i < n; i += 4) vst1q_f32(in + i, load(j.io + 4 * i));
  for (uint32_t i = 0; i < n; i += 4) vst1q_f32(t + i, vdupq_n_f32(0.0f));
  const float32x4_t r62 = j.v62, r63 = j.v63, r61 = j.v61, r60 = j.v60, r59 = j.v59, g12 = j.v12, g13 = j.v13;
  for (int k = 0; k < 8; ++k) {
    uint32_t pos = j.pos[k], i = 0;
    const uint32_t len = j.len[k];
    float32x4_t m = vdupq_n_f32(j.state[k]);
    while (i < n) {
      const uint32_t stop = i + (n - i < len - pos ? n - i : len - pos);
      uint8_t* d = j.line[k] + 4 * size_t(pos);
      pos += stop - i;
      do {
        __builtin_prefetch(d + 192);
        const float32x4_t x = load(d);
        const float32x4_t s = vmulq_laneq_f32(r62, m, 3);
        m = vpaddq_f32(vpaddq_f32(vmulq_f32(r59, x), vmulq_f32(r60, x)), vpaddq_f32(vmulq_f32(r61, x), vmulq_f32(r63, x)));
#if defined(REX_VMX_FUSED_MADD)
        const float32x4_t y = vfmaq_f32(vfmaq_f32(s, m, g12), vld1q_f32(in + i), g13);
#else
        const float32x4_t y = vaddq_f32(vmulq_f32(vld1q_f32(in + i), g13), vaddq_f32(vmulq_f32(m, g12), s));
#endif
        store(d, y);
        vst1q_f32(t + i, vaddq_f32(vld1q_f32(t + i), x));
        d += 16;
        i += 4;
      } while (i < stop);
      if (pos == len) pos = 0;
    }
    j.pos[k] = pos;
    j.state[k] = vgetq_lane_f32(m, 3);
  }
  const float32x4_t g8 = j.v8;
  for (int k = 0; k < 4; ++k) {
    uint32_t pos = j.all_pos[k], i = 0;
    const uint32_t len = kReverbAllPass[k];
    while (i < n) {
      const uint32_t stop = i + (n - i < len - pos ? n - i : len - pos);
      uint8_t* d = j.all[k] + 4 * size_t(pos);
      pos += stop - i;
      do {
        const float32x4_t y = load(d), v = vld1q_f32(t + i);
#if defined(REX_VMX_FUSED_MADD)
        store(d, vfmaq_f32(v, y, g8));
#else
        store(d, vaddq_f32(vmulq_f32(y, g8), v));
#endif
        vst1q_f32(t + i, vsubq_f32(y, v));
        d += 16;
        i += 4;
      } while (i < stop);
      if (pos == len) pos = 0;
    }
    j.all_pos[k] = pos;
  }
  const float32x4_t g5 = j.v5, g50 = j.v50;
  for (uint32_t i = 0; i < n; i += 4) {
    const float32x4_t dry = vmulq_f32(vld1q_f32(in + i), g50);
#if defined(REX_VMX_FUSED_MADD)
    store(j.io + 4 * i, vfmaq_f32(dry, vld1q_f32(t + i), g5));
#else
    store(j.io + 4 * i, vaddq_f32(vmulq_f32(vld1q_f32(t + i), g5), dry));
#endif
  }
}

// MPayne3-nx (2026-12-15): whether the channel's samples, states and the stretches of the lines they pass are all 0 and
// its factors finite: the run would leave them so (app/src/cpu/hot/mp3_silence.h). Then only the positions move.
inline bool ReverbChannelSilent(const ReverbChannelJob& j) {
  namespace quiet = ::mpayne3::silence;
  if (!quiet::Zero(j.io, 4 * j.n)) return false;
  uint32_t state[8], any = 0;
  std::memcpy(state, j.state, 32);
  for (const uint32_t s : state) any |= s << 1;
  if (any != 0) return false;
  if (VoiceMixTop(j.v62, j.v63, j.v61, j.v60, j.v59, j.v12) >= 0x7F800000u ||
      VoiceMixTop(j.v13, j.v8, j.v5, j.v50, j.v50, j.v50) >= 0x7F800000u)
    return false;
  const auto stretch = [&j](const uint8_t* line, uint32_t len, uint32_t pos) {
    if (j.n >= len) return quiet::Zero(line, 4 * len);
    const uint32_t first = j.n < len - pos ? j.n : len - pos;
    return quiet::Zero(line + 4 * size_t(pos), 4 * first) && quiet::Zero(line, 4 * (j.n - first));
  };
  for (int k = 0; k < 8; ++k)
    if (!stretch(j.line[k], j.len[k], j.pos[k])) return false;
  for (int k = 0; k < 4; ++k)
    if (!stretch(j.all[k], kReverbAllPass[k], j.all_pos[k])) return false;
  return true;
}
inline void ReverbChannelSkip(ReverbChannelJob& j) {
  for (int k = 0; k < 8; ++k) j.pos[k] = (j.pos[k] + j.n) % j.len[k];
  for (int k = 0; k < 4; ++k) j.all_pos[k] = (j.all_pos[k] + j.n) % kReverbAllPass[k];
}

constexpr int kReverbRanges = 25;
inline uint64_t g_reverb_ranges[8][kReverbRanges];  // the last ranges found apart, by channel (the mixer's thread alone)
bool ReverbRangesApart(const uint64_t* ranges);     // start << 32 | bytes each (cold; app/src/mpayne3_audio.cpp)
void ReverbChannelVerifyBegin(const ReverbChannelJob& j, const ReverbChannelPlace& place);
#endif  // __aarch64__
void ReverbChannelVerifyEnd();

// Called by the patched copy for an enabled channel (flush mode on, as in the loops): obj = r3, at = r11 (4 * the
// channel), in = r20, out = r5 + 4 * r19, lens = r25; v = v62 v63 v61 v60 v59 v12 v13 v8 v5 v50. True: the channel is done.
template <class Mark>
[[gnu::always_inline]] inline bool ReverbChannel([[maybe_unused]] uint8_t* base, [[maybe_unused]] uint32_t obj,
                                                 [[maybe_unused]] uint32_t at, [[maybe_unused]] uint32_t n,
                                                 [[maybe_unused]] uint32_t in, [[maybe_unused]] uint32_t out,
                                                 [[maybe_unused]] uint32_t lens,
                                                 [[maybe_unused]] const void* const (&v)[10],
                                                 [[maybe_unused]] bool* verifying, [[maybe_unused]] Mark mark) {
#if defined(__aarch64__)
  if (!ReverbChannelOn()) return false;
  const auto host = [base](uint32_t ea) {
#if defined(REX_PHYS_HOST_OFFSET)
    return base + ea + REX_PHYS_HOST_OFFSET(ea);
#else
    return base + ea;
#endif
  };
  const auto word = [&](uint32_t ea) {
    uint32_t w;
    std::memcpy(&w, host(ea), 4);
    return __builtin_bswap32(w);
  };
  if (n == 0 || n > kReverbMaxSamples || (n & 31) != 0 || in != out || (in & 15) != 0 || at > 28) [[unlikely]] {
    ReverbChannelNote(2, n);
    return false;
  }
  const uint32_t t144 = word(obj + 144) + at, t148 = word(obj + 148) + at, t152 = word(obj + 152) + at;
  const uint32_t t168 = word(obj + 168) + at, t172 = word(obj + 172) + at;
  const uint32_t lines = word(t144), states = word(t148), poss = word(t152), alls = word(t168), all_poss = word(t172);
  uint64_t r[kReverbRanges];
  const auto range = [](uint32_t ea, uint32_t bytes) { return uint64_t(ea) << 32 | bytes; };
  ReverbChannelJob j;
  uint32_t ea[8], all_ea[4], bad = 0;
  for (int k = 0; k < 8; ++k) {
    ea[k] = word(lines + 4 * k);
    const uint32_t len = word(lens + 4 * k), pos = word(poss + 4 * k);
    bad |= (ea[k] & 15) | (len & 3) | (pos & 3) | uint32_t(pos >= len) | uint32_t(len > kReverbMaxLine);
    j.len[k] = len;
    j.pos[k] = pos;
    r[k] = range(ea[k], 4 * len);
  }
  for (int k = 0; k < 4; ++k) {
    all_ea[k] = word(alls + 4 * k);
    const uint32_t pos = word(all_poss + 4 * k);
    bad |= (all_ea[k] & 15) | (pos & 3) | uint32_t(pos >= kReverbAllPass[k]);
    j.all_pos[k] = pos;
    r[8 + k] = range(all_ea[k], 4 * kReverbAllPass[k]);
  }
  if (bad != 0) [[unlikely]] {
    ReverbChannelNote(2, n);
    return false;
  }
  r[12] = range(poss, 32);
  r[13] = range(all_poss, 16);
  r[14] = range(states, 32);
  r[15] = range(in, 4 * n);
  r[16] = range(t144, 4);
  r[17] = range(t148, 4);
  r[18] = range(t152, 4);
  r[19] = range(t168, 4);
  r[20] = range(t172, 4);
  r[21] = range(lines, 32);
  r[22] = range(alls, 16);
  r[23] = range(obj + 144, 60);
  r[24] = range(lens, 32);
  uint64_t* const known = g_reverb_ranges[at >> 2];
  if (std::memcmp(known, r, sizeof r) != 0) [[unlikely]] {
    if (!ReverbRangesApart(r)) {
      ReverbChannelNote(1, n);
      return false;
    }
    std::memcpy(known, r, sizeof r);
  }
  for (int k = 0; k < 8; ++k) {
    j.line[k] = host(ea[k]);
    const uint32_t w = word(states + 4 * k);
    std::memcpy(&j.state[k], &w, 4);
  }
  for (int k = 0; k < 4; ++k) j.all[k] = host(all_ea[k]);
  j.io = host(in);
  j.n = n;
  j.v62 = VoiceMixFrom(v[0]);
  j.v63 = VoiceMixFrom(v[1]);
  j.v61 = VoiceMixFrom(v[2]);
  j.v60 = VoiceMixFrom(v[3]);
  j.v59 = VoiceMixFrom(v[4]);
  j.v12 = VoiceMixFrom(v[5]);
  j.v13 = VoiceMixFrom(v[6]);
  j.v8 = VoiceMixFrom(v[7]);
  j.v5 = VoiceMixFrom(v[8]);
  j.v50 = VoiceMixFrom(v[9]);
  ReverbChannelNote(0, n);
  if (ReverbChannelVerifyOn()) [[unlikely]] {
    ReverbChannelVerifyBegin(j, ReverbChannelPlace{host(poss), host(all_poss), host(states)});
    *verifying = true;
    return false;
  }
  const auto pages = [&mark](uint32_t from, uint32_t bytes) {
    for (uint64_t p = from & ~0xFFFu; p < uint64_t(from) + bytes; p += 0x1000) mark(uint32_t(p));
  };
  const auto put = [&](uint32_t to, uint32_t w) {
    w = __builtin_bswap32(w);
    std::memcpy(host(to), &w, 4);
  };
  if (::mpayne3::silence::On()) {
    const bool silent = ReverbChannelSilent(j);
    ::mpayne3::silence::Note(::mpayne3::silence::kReverb, silent);
    if (silent) {
      ReverbChannelSkip(j);
      for (int k = 0; k < 8; ++k) put(poss + 4 * k, j.pos[k]);
      for (int k = 0; k < 4; ++k) put(all_poss + 4 * k, j.all_pos[k]);
      pages(poss, 32);
      pages(all_poss, 16);
      return true;
    }
  }
  const auto stretch = [&](uint32_t from, uint32_t len, uint32_t pos) {
    if (n >= len) return pages(from, 4 * len);
    const uint32_t first = n < len - pos ? n : len - pos;
    pages(from + 4 * pos, 4 * first);
    if (first < n) pages(from, 4 * (n - first));
  };
  for (int k = 0; k < 8; ++k) stretch(ea[k], j.len[k], j.pos[k]);
  for (int k = 0; k < 4; ++k) stretch(all_ea[k], kReverbAllPass[k], j.all_pos[k]);
  ReverbChannelRun(j);
  for (int k = 0; k < 8; ++k) {
    put(poss + 4 * k, j.pos[k]);
    uint32_t w;
    std::memcpy(&w, &j.state[k], 4);
    put(states + 4 * k, w);
  }
  for (int k = 0; k < 4; ++k) put(all_poss + 4 * k, j.all_pos[k]);
  pages(poss, 32);
  pages(states, 32);
  pages(all_poss, 16);
  pages(in, 4 * n);
  return true;
#else
  return false;
#endif
}

}  // namespace mpayne3::audio
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
