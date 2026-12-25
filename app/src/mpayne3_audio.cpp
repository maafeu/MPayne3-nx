// MPayne3-nx (2026-12-04): the keys, the log and the verify check of app/src/cpu/hot/mp3_audio_natives.h (the audio
// limiter's window maxima, sub_82C26BF8; the copy is changed by tools/mp3_patch_limiter.py).
#include "cpu/hot/mp3_audio_natives.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/diet_ops.h>  // rex::ppc::SingleToDoubleAnyMode / DoubleToSingleAnyMode

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_limiter_window_max, true, "MPayne3",
                    "The audio mixer's peak limiter (sub_82C26BF8): its 21-sample window maxima computed once per "
                    "channel instead of for every sample (exact: app/src/cpu/hot/mp3_audio_natives.h). In-run A/B 989 "
                    "turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_limiter_window_verify, false, "MPayne3",
                    "mpayne3_limiter_window_max: also take every window in the game's order and compare (the first "
                    "mismatches and a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mpayne3_reverb_dots, true, "MPayne3",
                    "The audio mixer's reverb (sub_82C28858): each delay line's four matrix products made at once with "
                    "pairwise adds instead of four dot products, two permutes and a merge (exact: "
                    "app/src/cpu/hot/mp3_audio_natives.h). In-run A/B 992 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_reverb_dots_verify, false, "MPayne3",
                    "mpayne3_reverb_dots: also run the original statements for every delay line and compare the bits "
                    "(the first mismatches and a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mpayne3_voice_mix, true, "MPayne3",
                    "The audio mixer's 5.1 voice mix (sub_82FCD0E0): its main loop in one NEON form, each float's bytes "
                    "reversed once and the buffer's range and cards checked once (exact: "
                    "app/src/cpu/hot/mp3_audio_natives.h). In-run A/B 997 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_voice_mix_verify, false, "MPayne3",
                    "mpayne3_voice_mix: mix into a copy of the buffer, let the original loop run and compare the bytes "
                    "and the gains (the first mismatches and a count every 60 s in the log). A check, slower; off by "
                    "default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mpayne3_resample, true, "MPayne3",
                    "The audio mixer's resampler (sub_82FF0F10): its loops of sixteen and four outputs as one NEON loop, "
                    "each pair of samples one load (exact: app/src/cpu/hot/mp3_audio_natives.h). In-run A/B 998 turns it "
                    "off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_resample_verify, false, "MPayne3",
                    "mpayne3_resample: resample into a buffer, let the original loops run and compare the output, the "
                    "phase and the fractions (the first mismatches and a count every 60 s in the log). A check, slower; "
                    "off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mpayne3_reverb_channel, true, "MPayne3",
                    "The audio mixer's reverb (sub_82C28858): each channel's eight delay lines and four all-pass lines run "
                    "one line at a time over the whole buffer, positions and states in registers (exact: "
                    "app/src/cpu/hot/mp3_audio_natives.h). In-run A/B 999 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_reverb_channel_verify, false, "MPayne3",
                    "mpayne3_reverb_channel: run on copies of the channel's lines, let the original run and compare every "
                    "line, position, state and sample (the first mismatches and a count every 60 s in the log). A check, "
                    "slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::audio {
namespace {
std::atomic<bool> g_noted[5];
std::atomic<uint64_t> g_declined[5];
std::atomic<uint64_t> g_verified{0};
std::atomic<uint64_t> g_mismatched{0};
std::atomic<uint32_t> g_mismatch_lines{0};
std::atomic<int64_t> g_verify_last_ms{0};

constexpr const char* kWhat[] = {"used", "the sample count", "a range across 0xE0000000", "the output overlapping the input",
                                 "a NaN"};

uint32_t LoadBits(const uint8_t* p) {
  uint32_t w;
  std::memcpy(&w, p, 4);
  return __builtin_bswap32(w);
}

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace

bool LimiterWindowOn() {
  static const bool on = REXCVAR_GET(mpayne3_limiter_window_max);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 989;
}

bool LimiterWindowVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_limiter_window_verify);
  return on;
}

void LimiterWindowNote(int what, uint32_t n) {
  if (what < 0 || what > 4) return;
  if (what != kLimiterUsed) g_declined[what].fetch_add(1, std::memory_order_relaxed);
  if (g_noted[what].load(std::memory_order_relaxed) || g_noted[what].exchange(true)) return;
  if (what == kLimiterUsed)
    REXLOG_INFO("[mpayne3_limiter] window maxima at once: the first channel taken ({} samples; sub_82C26BF8's patched "
                "copy runs, mpayne3_limiter_window_max)",
                n);
  else
    REXLOG_INFO("[mpayne3_limiter] a channel declined ({} samples): {}; it ran the original loops (logged once per "
                "reason)",
                n, kWhat[what]);
}

// The game's order for every sample (the copy's loop: fsubs with flush off, then the select), against m.
void LimiterWindowVerify(const uint8_t* hist, const uint8_t* in, uint32_t n, const uint32_t* m) {
  auto x = [&](int64_t k) { return k < 0 ? LoadBits(hist + 4 * (k + 20)) : LoadBits(in + 4 * k); };
  uint64_t bad = 0;
  for (uint32_t i = 0; i < n; ++i) {
    double f0 = std::fabs(rex::ppc::SingleToDoubleAnyMode(x(i)));
    for (int64_t k = int64_t(i) - 20; k < int64_t(i); ++k) {
      const double e = std::fabs(rex::ppc::SingleToDoubleAnyMode(x(k)));
      const double d = double(rex::ppc::DoubleToSingleAnyMode(f0 - e));
      f0 = d >= 0.0 ? f0 : e;
    }
    const double got = rex::ppc::SingleToDoubleAnyMode(m[i]);
    if (std::bit_cast<uint64_t>(got) != std::bit_cast<uint64_t>(f0)) {
      ++bad;
      if (g_mismatch_lines.fetch_add(1, std::memory_order_relaxed) < 20)
        REXLOG_WARN("[mpayne3_limiter] verify: sample {} of {}: the game's order gives {:016X}, the maxima {:016X}", i,
                    n, std::bit_cast<uint64_t>(f0), std::bit_cast<uint64_t>(got));
    }
  }
  const uint64_t verified = g_verified.fetch_add(n, std::memory_order_relaxed) + n;
  const uint64_t mismatched = g_mismatched.fetch_add(bad, std::memory_order_relaxed) + bad;
  const int64_t now = NowMs();
  int64_t last = g_verify_last_ms.load(std::memory_order_relaxed);
  if (last == 0) {
    g_verify_last_ms.store(now, std::memory_order_relaxed);
  } else if (now - last >= 60000 && g_verify_last_ms.compare_exchange_strong(last, now)) {
    REXLOG_INFO("[mpayne3_limiter] verify: {} samples compared, {} differ; channels declined: {} count, {} range, {} "
                "overlap, {} NaN",
                verified, mismatched, g_declined[1].load(), g_declined[2].load(), g_declined[3].load(),
                g_declined[4].load());
  }
}


// --- the reverb's matrix products (sub_82C28858) ---
namespace {
std::atomic<bool> g_rv_noted[2];
uint64_t g_rv_verified = 0;  // the mixer's thread alone (ReverbDotsPrepare, which runs on it, flushes)
uint64_t g_rv_mismatched = 0;
uint32_t g_rv_mismatch_lines = 0;
int64_t g_rv_verify_last_ms = 0;

[[gnu::cold, gnu::noinline]] void ReverbDotsNoteFirst(bool taken) {
  if (taken)
    REXLOG_INFO("[mpayne3_reverb] matrix products at once: the first delay-line pass taken (sub_82C28858's patched "
                "copy runs, mpayne3_reverb_dots{})", ReverbDotsVerifyOn() ? ", with mpayne3_reverb_dots_verify" : "");
  else
    REXLOG_INFO("[mpayne3_reverb] a delay-line pass declined: the permute controls v6/v7 are not the function's two "
                "constants; it ran the original statements (logged once)");
}
}  // namespace

bool ReverbDotsOn() {
  static const bool on = REXCVAR_GET(mpayne3_reverb_dots);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 992;
}

bool ReverbDotsVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_reverb_dots_verify);
  return on;
}

void ReverbDotsNote(bool taken) {
  if (g_rv_noted[taken].load(std::memory_order_relaxed) || g_rv_noted[taken].exchange(true)) return;
  ReverbDotsNoteFirst(taken);
}

[[gnu::cold, gnu::noinline]] void ReverbDotsVerifyFlush() {
  ReverbVerifyTally& t = g_reverb_tally;
  if (t.differ != 0 && g_rv_mismatch_lines++ < 20) {
    REXLOG_WARN("[mpayne3_reverb] verify: {} of {} delay lines differ; the first: the original statements give {:08X} "
                "{:08X} {:08X} {:08X} (v58 {:08X}), the products at once {:08X} {:08X} {:08X} {:08X} ({:08X})",
                t.differ, t.compared, t.want[0], t.want[1], t.want[2], t.want[3], t.want[4], t.got[0], t.got[1],
                t.got[2], t.got[3], t.got[4]);
  }
  g_rv_verified += t.compared;
  g_rv_mismatched += t.differ;
  t = ReverbVerifyTally{};
  const int64_t now = NowMs();
  if (g_rv_verify_last_ms == 0) {
    g_rv_verify_last_ms = now;
  } else if (now - g_rv_verify_last_ms >= 60000) {
    g_rv_verify_last_ms = now;
    REXLOG_INFO("[mpayne3_reverb] verify: {} delay-line products compared, {} differ", g_rv_verified, g_rv_mismatched);
  }
}

// --- the 5.1 voice mix (sub_82FCD0E0) ---
namespace {
constexpr const char* kMixWhat[] = {"used", "a range across 0xE0000000", "the samples overlapping the buffer",
                                    "the count or the buffer's alignment", "a gain or a step that is not finite"};
std::atomic<bool> g_mix_noted[5];
std::atomic<uint64_t> g_mix_declined[5];
#if defined(__aarch64__)
// The verify mode's copy of the buffer: the mixer's thread alone runs the mix.
alignas(16) uint8_t g_mix_copy[96 * kVoiceMixMaxGroups];
alignas(16) float g_mix_v0[4], g_mix_v13[4], g_mix_v12[4];
uint32_t g_mix_groups = 0;
bool g_mix_add = false;
uint64_t g_mix_calls = 0, g_mix_passes = 0, g_mix_first = 0, g_mix_bad = 0;
uint32_t g_mix_lines = 0;
bool g_mix_quiet = false;    // the copy was left as it was (mp3_silence.h)
uint64_t g_mix_quiets = 0;
int64_t g_mix_last_ms = 0;
#endif
}  // namespace

bool VoiceMixOn() {
  static const bool on = REXCVAR_GET(mpayne3_voice_mix);
  const int off = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed);
  return on && off != 997 && off != 990;  // 990: the round of 2026-12-15 together
}

bool VoiceMixVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_voice_mix_verify);
  return on;
}

void VoiceMixNote(int what, uint32_t groups) {
  if (what != 0) g_mix_declined[what].fetch_add(1, std::memory_order_relaxed);
  if (g_mix_noted[what].load(std::memory_order_relaxed) || g_mix_noted[what].exchange(true)) return;
  if (what == 0)
    REXLOG_INFO("[mpayne3_voice_mix] the first run of {} passes taken (sub_82FCD0E0's patched copy runs{})", groups,
                VoiceMixVerifyOn() ? ", with mpayne3_voice_mix_verify: the original mixes, compared" : "");
  else
    REXLOG_INFO("[mpayne3_voice_mix] a run of {} passes declined: {}; the original loop ran (logged once per reason)",
                groups, kMixWhat[what]);
}

#if defined(__aarch64__)
[[gnu::cold, gnu::noinline]] void VoiceMixVerifyBegin(const uint8_t* dst, const uint8_t* src, uint32_t groups, bool add,
                                                      const void* v0, const void* v13, const void* v12, const void* v61,
                                                      const void* v62, const void* v63) {
  std::memcpy(g_mix_copy, dst, 96 * size_t(groups));
  float32x4_t g0 = VoiceMixFrom(v0), g13 = VoiceMixFrom(v13), g12 = VoiceMixFrom(v12), ls = g0, le = g0;
  const float32x4_t s61 = VoiceMixFrom(v61), s62 = VoiceMixFrom(v62), s63 = VoiceMixFrom(v63);
  g_mix_quiet = ::mpayne3::silence::On() &&
                VoiceMixSilent(VoiceMixTop(g0, g13, g12, s61, s62, s63), add, src, groups);
  g_mix_quiets += g_mix_quiet;
  if (g_mix_quiet) {  // as the native leaves it: the buffer as it is, the gains through one addition
    g0 = vaddq_f32(g0, s61);
    g13 = vaddq_f32(g13, s62);
    g12 = vaddq_f32(g12, s63);
  } else if (add)
    VoiceMixLoop<true>(g_mix_copy, src, groups, g0, g13, g12, s61, s62, s63, ls, le);
  else
    VoiceMixLoop<false>(g_mix_copy, src, groups, g0, g13, g12, s61, s62, s63, ls, le);
  VoiceMixTo(g_mix_v0, g0);
  VoiceMixTo(g_mix_v13, g13);
  VoiceMixTo(g_mix_v12, g12);
  g_mix_groups = groups;
  g_mix_add = add;
}

[[gnu::cold, gnu::noinline]] void VoiceMixVerifyEnd(const uint8_t* dst, const void* v0, const void* v13,
                                                    const void* v12) {
  ++g_mix_calls;
  g_mix_passes += g_mix_groups;
  if (!g_mix_add) ++g_mix_first;
  const bool gains = std::memcmp(v0, g_mix_v0, 16) == 0 && std::memcmp(v13, g_mix_v13, 16) == 0 &&
                     std::memcmp(v12, g_mix_v12, 16) == 0;
  const bool same = g_mix_quiet ? ::mpayne3::silence::SameButZeroSigns(dst, g_mix_copy, 96 * g_mix_groups)
                                : std::memcmp(dst, g_mix_copy, 96 * size_t(g_mix_groups)) == 0;
  if (!gains || !same) {
    ++g_mix_bad;
    if (g_mix_lines++ < 20) {
      uint32_t at = 0;
      while (at < 96 * g_mix_groups && dst[at] == g_mix_copy[at]) ++at;
      REXLOG_WARN("[mpayne3_voice_mix] verify: a run of {} passes differs (gains {}), the first byte at {} of {}",
                  g_mix_groups, gains ? "the same" : "differ", at, 96 * g_mix_groups);
    }
  }
  const int64_t now = NowMs();
  if (g_mix_last_ms == 0) {
    g_mix_last_ms = now;
  } else if (now - g_mix_last_ms >= 60000) {
    g_mix_last_ms = now;
    REXLOG_INFO("[mpayne3_voice_mix] verify: {} runs compared ({} passes of four samples, {} runs a buffer's first "
                "voice, {} at gain 0 left out), {} differ; declined: {} range, {} overlap, {} count, {} gains",
                g_mix_calls, g_mix_passes, g_mix_first, g_mix_quiets, g_mix_bad, g_mix_declined[1].load(), g_mix_declined[2].load(),
                g_mix_declined[3].load(), g_mix_declined[4].load());
  }
}
#else
void VoiceMixVerifyBegin(const uint8_t*, const uint8_t*, uint32_t, bool, const void*, const void*, const void*,
                         const void*, const void*, const void*) {}
void VoiceMixVerifyEnd(const uint8_t*, const void*, const void*, const void*) {}
#endif

// --- the resampler (sub_82FF0F10) ---
namespace {
constexpr const char* kRsWhat[] = {"used", "a range across 0xE0000000", "the samples overlapping the output",
                                   "the count, the phase, the step or an odd source"};
std::atomic<bool> g_rs_noted[4];
std::atomic<uint64_t> g_rs_declined[4];
#if defined(__aarch64__)
alignas(16) uint8_t g_rs_out[16 * kResampleMaxGroups];  // the mixer's thread alone resamples
alignas(16) float g_rs_v0[4];
uint32_t g_rs_groups = 0;
uint64_t g_rs_phase = 0, g_rs_src = 0;
uint64_t g_rs_calls = 0, g_rs_total = 0, g_rs_bad = 0;
uint32_t g_rs_lines = 0;
int64_t g_rs_last_ms = 0;
#endif
}  // namespace

bool ResampleOn() {
  static const bool on = REXCVAR_GET(mpayne3_resample);
  const int off = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed);
  return on && off != 998 && off != 990;  // 990: the round of 2026-12-15 together
}

bool ResampleVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_resample_verify);
  return on;
}

void ResampleNote(int what, uint32_t groups) {
  if (what != 0) g_rs_declined[what].fetch_add(1, std::memory_order_relaxed);
  if (g_rs_noted[what].load(std::memory_order_relaxed) || g_rs_noted[what].exchange(true)) return;
  if (what == 0)
    REXLOG_INFO("[mpayne3_resample] the first run of {} groups of four taken (sub_82FF0F10's patched copy runs{})",
                groups, ResampleVerifyOn() ? ", with mpayne3_resample_verify: the original's output, compared" : "");
  else
    REXLOG_INFO("[mpayne3_resample] a run of {} groups declined: {}; the original loops ran (logged once per reason)",
                groups, kRsWhat[what]);
}

#if defined(__aarch64__)
[[gnu::cold, gnu::noinline]] void ResampleVerifyBegin(const uint8_t* src, uint32_t groups, uint64_t phase,
                                                      uint64_t step, uint64_t src_reg) {
  uint32x4_t frac;
  const uint64_t q = ResampleLoop(g_rs_out, src, groups, phase, step, frac);
  VoiceMixTo(g_rs_v0, vreinterpretq_f32_u32(frac));
  g_rs_groups = groups;
  g_rs_phase = q & 0xFFFFFFFFull;
  g_rs_src = src_reg + 2 * (q >> 32);
}

[[gnu::cold, gnu::noinline]] void ResampleVerifyEnd(const uint8_t* dst, uint64_t phase, uint64_t src_reg,
                                                    const void* v0) {
  ++g_rs_calls;
  g_rs_total += g_rs_groups;
  const bool state = phase == g_rs_phase && src_reg == g_rs_src && std::memcmp(v0, g_rs_v0, 16) == 0;
  if (!state || std::memcmp(dst, g_rs_out, 16 * size_t(g_rs_groups)) != 0) {
    ++g_rs_bad;
    if (g_rs_lines++ < 20) {
      uint32_t at = 0;
      while (at < 16 * g_rs_groups && dst[at] == g_rs_out[at]) ++at;
      REXLOG_WARN("[mpayne3_resample] verify: a run of {} groups differs (the state {}), the first byte at {} of {}",
                  g_rs_groups, state ? "the same" : "differs", at, 16 * g_rs_groups);
    }
  }
  const int64_t now = NowMs();
  if (g_rs_last_ms == 0) {
    g_rs_last_ms = now;
  } else if (now - g_rs_last_ms >= 60000) {
    g_rs_last_ms = now;
    REXLOG_INFO("[mpayne3_resample] verify: {} runs compared ({} groups of four outputs), {} differ; declined: {} "
                "range, {} overlap, {} count",
                g_rs_calls, g_rs_total, g_rs_bad, g_rs_declined[1].load(), g_rs_declined[2].load(),
                g_rs_declined[3].load());
  }
}
#else
void ResampleVerifyBegin(const uint8_t*, uint32_t, uint64_t, uint64_t, uint64_t) {}
void ResampleVerifyEnd(const uint8_t*, uint64_t, uint64_t, const void*) {}
#endif

// --- the reverb's channel (sub_82C28858) ---
namespace {
constexpr const char* kRcWhat[] = {"used", "two of its ranges overlap or one crosses 0xE0000000",
                                   "the sample count, the in-place samples, an alignment, a length or a position"};
std::atomic<bool> g_rc_noted[3];
std::atomic<uint64_t> g_rc_declined[3];
#if defined(__aarch64__)
// The verify mode's copies: the mixer's thread alone runs the reverb.
alignas(16) uint8_t g_rc_lines[8][4 * kReverbMaxLine];
alignas(16) uint8_t g_rc_all[4][4 * 556];
alignas(16) uint8_t g_rc_io[4 * kReverbMaxSamples];
ReverbChannelJob g_rc_game, g_rc_copy;
ReverbChannelPlace g_rc_place;
uint64_t g_rc_calls = 0, g_rc_bad = 0;
uint32_t g_rc_lines_logged = 0;
bool g_rc_quiet = false;  // the copy's positions alone were moved (mp3_silence.h)
uint64_t g_rc_quiets = 0;
int64_t g_rc_last_ms = 0;
#endif
}  // namespace

bool ReverbChannelOn() {
  static const bool on = REXCVAR_GET(mpayne3_reverb_channel);
  const int off = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed);
  return on && off != 999 && off != 990;  // 990: the round of 2026-12-15 together
}

bool ReverbChannelVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_reverb_channel_verify);
  return on;
}

void ReverbChannelNote(int what, uint32_t n) {
  if (what != 0) g_rc_declined[what].fetch_add(1, std::memory_order_relaxed);
  if (g_rc_noted[what].load(std::memory_order_relaxed) || g_rc_noted[what].exchange(true)) return;
  if (what == 0)
    REXLOG_INFO("[mpayne3_reverb_channel] the first channel of {} samples taken (sub_82C28858's patched copy runs{})", n,
                ReverbChannelVerifyOn() ? ", with mpayne3_reverb_channel_verify: the original's output, compared" : "");
  else
    REXLOG_INFO("[mpayne3_reverb_channel] a channel of {} samples declined: {}; the original statements ran (logged once "
                "per reason)", n, kRcWhat[what]);
}

#if defined(__aarch64__)
[[gnu::cold, gnu::noinline]] bool ReverbRangesApart(const uint64_t* ranges) {
  uint64_t s[kReverbRanges];
  for (int i = 0; i < kReverbRanges; ++i) {
    const uint32_t ea = uint32_t(ranges[i] >> 32), bytes = uint32_t(ranges[i]);
    if (!LimiterRangeOk(ea, bytes)) return false;
    const uint64_t key = uint64_t(VoiceMixPhys(ea)) << 32 | bytes;
    int k = i;
    for (; k > 0 && s[k - 1] > key; --k) s[k] = s[k - 1];
    s[k] = key;
  }
  for (int i = 1; i < kReverbRanges; ++i)
    if ((s[i - 1] >> 32) + uint32_t(s[i - 1]) > (s[i] >> 32)) return false;
  return true;
}

[[gnu::cold, gnu::noinline]] void ReverbChannelVerifyBegin(const ReverbChannelJob& j, const ReverbChannelPlace& place) {
  g_rc_game = j;
  g_rc_copy = j;
  g_rc_place = place;
  for (int k = 0; k < 8; ++k) {
    std::memcpy(g_rc_lines[k], j.line[k], 4 * size_t(j.len[k]));
    g_rc_copy.line[k] = g_rc_lines[k];
  }
  for (int k = 0; k < 4; ++k) {
    std::memcpy(g_rc_all[k], j.all[k], 4 * size_t(kReverbAllPass[k]));
    g_rc_copy.all[k] = g_rc_all[k];
  }
  std::memcpy(g_rc_io, j.io, 4 * size_t(j.n));
  g_rc_copy.io = g_rc_io;
  g_rc_quiet = ::mpayne3::silence::On() && ReverbChannelSilent(g_rc_copy);
  g_rc_quiets += g_rc_quiet;
  if (g_rc_quiet)
    ReverbChannelSkip(g_rc_copy);
  else
    ReverbChannelRun(g_rc_copy);
}

[[gnu::cold, gnu::noinline]] void ReverbChannelVerifyEnd() {
  ++g_rc_calls;
  const ReverbChannelJob &g = g_rc_game, &c = g_rc_copy;
  uint32_t bad = 0;  // bits 0-7 a line, 8-11 an all-pass line, 12 a position, 13 a state, 14 the samples
  const auto differ = [](const void* a, const void* b, size_t bytes) {
    return g_rc_quiet ? !::mpayne3::silence::SameButZeroSigns(a, b, uint32_t(bytes)) : std::memcmp(a, b, bytes) != 0;
  };
  for (int k = 0; k < 8; ++k) {
    if (differ(g.line[k], c.line[k], 4 * size_t(g.len[k]))) bad |= 1u << k;
    if (LoadBits(g_rc_place.pos + 4 * k) != c.pos[k]) bad |= 1u << 12;
    const uint32_t sign = g_rc_quiet ? 0x7FFFFFFFu : 0xFFFFFFFFu;  // a state left at 0
    if (((LoadBits(g_rc_place.state + 4 * k) ^ std::bit_cast<uint32_t>(c.state[k])) & sign) != 0) bad |= 1u << 13;
  }
  for (int k = 0; k < 4; ++k) {
    if (differ(g.all[k], c.all[k], 4 * size_t(kReverbAllPass[k]))) bad |= 1u << (8 + k);
    if (LoadBits(g_rc_place.all_pos + 4 * k) != c.all_pos[k]) bad |= 1u << 12;
  }
  if (differ(g.io, c.io, 4 * size_t(g.n))) bad |= 1u << 14;
  if (bad != 0) {
    ++g_rc_bad;
    if (g_rc_lines_logged++ < 20)
      REXLOG_WARN("[mpayne3_reverb_channel] verify: a channel of {} samples differs (mask {:04X}: 0-7 the lines, 8-11 "
                  "the all-pass lines, 12 a position, 13 a state, 14 the samples)", g.n, bad);
  }
  const int64_t now = NowMs();
  if (g_rc_last_ms == 0) {
    g_rc_last_ms = now;
  } else if (now - g_rc_last_ms >= 60000) {
    g_rc_last_ms = now;
    REXLOG_INFO("[mpayne3_reverb_channel] verify: {} channels compared ({} silent, left out), {} differ; declined: {} "
                "ranges, {} sizes", g_rc_calls, g_rc_quiets, g_rc_bad, g_rc_declined[1].load(), g_rc_declined[2].load());
  }
}
#else
void ReverbChannelVerifyEnd() {}
#endif

}  // namespace mpayne3::audio
