// MPayne3-nx (2026-12-15): the mixer's work on silence, not done (the same sound).
//
// THE GAME
//   Every 256 samples the mixer (one thread, 44-46 % of a core in the later chapters) mixes each voice into four
//   six-channel buffers and runs each buffer's effects. Counted on the PC in the nightclub, the fire and s_nyc2:
//     - 65-75 % of the voice mixes (sub_82FCD0E0's loop) have all six gains 0 (the sends a voice does not use): the loop
//       reads the voice and the buffer, adds 0 to every sample and writes the buffer back;
//     - 41-68 % of the reverb's channels (sub_82C28858) and 67-83 % of the filter cascade's calls (sub_82C25C30) have
//       only zeros as input and only zeros in what they hold from before: their output is zeros again.
//
// THE CHANGE
//   Each is tested first and left out when it cannot change a sample:
//     - a voice mix: every gain and gain step 0, the buffer not the first voice's (that one writes it), and every sample
//       of the voice finite (infinity * 0 is a NaN). The gains go through their one addition (-0 + 0 is +0);
//     - the reverb's channel: its input, its states and the stretches of its twelve delay lines that these samples pass
//       all 0, its factors finite. Only the positions move. Nothing else of the lines is read by these samples;
//     - the filter cascade: every sample of its channels and their states 0, the coefficients finite;
//     - the one-channel filter (sub_82C29870): the samples and its three states 0, its coefficients up to date and
//       finite;
//     - the two copies between six channels one after the other and six side by side (sub_82C2A550, sub_82C2A6F8; in
//       place, through a scratch buffer each of them writes before it reads it): all 256 * 6 samples 0.
//   "0" here is +0 or -0. The one difference: the original may turn a -0 into a +0 or the other way round, and here it
//   stays. The two are the same number in every operation the mixer does (it has no division by a sample and takes no
//   reciprocal of one), and both are 0 in the 16-bit output.
//
// THE KEYS
//   mpayne3_mixer_silence (true). In-run A/B 974 turns it off in the off half. The checks: mpayne3_voice_mix_verify,
//   mpayne3_reverb_channel_verify and mpayne3_filter_cascade_verify go through it too (a -0 equals a +0 only where it was
//   used), and mpayne3_mixer_silence_verify runs the original of the last three on what is found silent and looks at what
//   it left. app/src/mpayne3_silence.cpp defines them; tools/mp3_patch_silence.py puts the last three into the copies.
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

namespace mpayne3::silence {

enum Kind { kMix, kReverb, kCascade, kOnePole, kInterleave, kKinds };

bool On();
bool VerifyOn();
// Counted for the log every 60 s: one call, left out or not.
void Note(Kind kind, bool skipped);
// The verify mode's result of one call (the last two kinds).
void Verified(Kind kind, bool same);

// Whether the bytes (a multiple of 16, in one stretch of host memory) hold only +0 and -0, as big-endian floats.
[[gnu::always_inline]] inline bool Zero(const uint8_t* p, uint32_t bytes) {
#if defined(__aarch64__)
  const uint32x4_t mask = vdupq_n_u32(0xFFFFFF7Fu);
  const auto at = [p](uint32_t i) { return vreinterpretq_u32_u8(vld1q_u8(p + i)); };
  uint32_t i = 0;
  for (; i + 64 <= bytes; i += 64) {
    const uint32x4_t o = vorrq_u32(vorrq_u32(at(i), at(i + 16)), vorrq_u32(at(i + 32), at(i + 48)));
    if (vmaxvq_u32(vandq_u32(o, mask)) != 0) return false;
  }
  for (; i < bytes; i += 16)
    if (vmaxvq_u32(vandq_u32(at(i), mask)) != 0) return false;
  return true;
#else
  for (uint32_t i = 0; i < bytes; i += 16) {
    uint64_t w[2];
    std::memcpy(w, p + i, 16);
    if (((w[0] | w[1]) & 0xFFFFFF7FFFFFFF7Full) != 0) return false;
  }
  return true;
#endif
}

// Whether no big-endian float of the bytes (a multiple of 16) is an infinity or a NaN.
[[gnu::always_inline]] inline bool Finite(const uint8_t* p, uint32_t bytes) {
#if defined(__aarch64__)
  const uint32x4_t exponent = vdupq_n_u32(0x0000807Fu);
  uint32x4_t bad = vdupq_n_u32(0);
  for (uint32_t i = 0; i < bytes; i += 16)
    bad = vorrq_u32(bad, vceqq_u32(vandq_u32(vreinterpretq_u32_u8(vld1q_u8(p + i)), exponent), exponent));
  return vmaxvq_u32(bad) == 0;
#else
  for (uint32_t i = 0; i < bytes; i += 4) {
    uint32_t w;
    std::memcpy(&w, p + i, 4);
    if ((w & 0x0000807Fu) == 0x0000807Fu) return false;
  }
  return true;
#endif
}

// The same floats, a -0 equal to a +0 (for the checks).
inline bool SameButZeroSigns(const void* a, const void* b, uint32_t bytes) {
  for (uint32_t i = 0; i < bytes; i += 4) {
    uint32_t x, y;
    std::memcpy(&x, static_cast<const uint8_t*>(a) + i, 4);
    std::memcpy(&y, static_cast<const uint8_t*>(b) + i, 4);
    if (x != y && ((x | y) & 0xFFFFFF7Fu) != 0) return false;
  }
  return true;
}

inline uint8_t* Host(uint8_t* base, uint32_t ea) {
#if defined(REX_PHYS_HOST_OFFSET)
  return base + ea + REX_PHYS_HOST_OFFSET(ea);
#elif defined(REX_RAW_ADDR)
  return static_cast<uint8_t*>(REX_RAW_ADDR(ea));
#else
  return base + ea;
#endif
}

inline bool OneStretch(uint32_t ea, uint32_t bytes) {  // not across the address space's end or 0xE0000000
  const uint64_t end = uint64_t(ea) + bytes;
  return end <= 0x100000000ull && !(ea < 0xE0000000u && end > 0xE0000000ull);
}

constexpr uint32_t kMaxSamples = 1024;

// sub_82C29870 (r3 its object, r4 the two frequencies, r5 the samples, r6 their count): whether the call leaves
// everything as it is.
[[gnu::always_inline]] inline bool OnePoleSilent(uint8_t* base, uint32_t obj, uint32_t params, uint32_t io, uint32_t n) {
  if (n == 0 || n > kMaxSamples || (n & 3) != 0 || !OneStretch(io, 4 * n) || !OneStretch(obj, 148) ||
      !OneStretch(params, 8))
    return false;
  const uint8_t* const o = Host(base, obj);
  // The samples first: they are what is usually not 0.
  if (!Zero(Host(base, io), 4 * n)) return false;
  uint32_t state[3], want[2], have[2];
  std::memcpy(state, o + 136, 12);
  if (((state[0] | state[1] | state[2]) & 0xFFFFFF7Fu) != 0) return false;
  std::memcpy(want, Host(base, params), 8);
  std::memcpy(have, o + 128, 8);  // the second frequency, then the first
  return want[0] == have[1] && want[1] == have[0] && Finite(o + 112, 16);
}

// sub_82C2A550 and sub_82C2A6F8 (r5 the samples, r6 the count a channel): the same. They copy 6,144 bytes back, so only
// for 256.
[[gnu::always_inline]] inline bool InterleaveSilent(uint8_t* base, uint32_t io, uint32_t n) {
  return n == 256 && (io & 15) == 0 && OneStretch(io, 6144) && Zero(Host(base, io), 6144);
}

// The patched copies' first statement: true, the call is done. 'original' runs the function's own statements (the verify
// mode alone).
template <class Original>
[[gnu::always_inline]] inline bool OnePole(uint8_t* base, uint32_t obj, uint32_t params, uint32_t io, uint32_t n,
                                           Original original) {
  if (!On()) return false;
  const bool silent = OnePoleSilent(base, obj, params, io, n);
  Note(kOnePole, silent);
  if (!silent) return false;
  if (VerifyOn()) [[unlikely]] {
    uint8_t before[148];
    std::memcpy(before, Host(base, obj), 148);
    original();
    Verified(kOnePole, Zero(Host(base, io), 4 * n) && SameButZeroSigns(before, Host(base, obj), 148));
  }
  return true;
}

template <class Original>
[[gnu::always_inline]] inline bool Interleave(uint8_t* base, uint32_t io, uint32_t n, Original original) {
  if (!On()) return false;
  const bool silent = InterleaveSilent(base, io, n);
  Note(kInterleave, silent);
  if (!silent) return false;
  if (VerifyOn()) [[unlikely]] {
    original();
    Verified(kInterleave, Zero(Host(base, io), 6144));
  }
  return true;
}

}  // namespace mpayne3::silence
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
