// MPayne3-nx (2026-12-15): the keys, the count and the verify check of the mixer's work on silence
// (app/src/cpu/hot/mp3_silence.h has the description).
#include "cpu/hot/mp3_silence.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_mixer_silence, true, "MPayne3",
                    "The audio mixer leaves out the voice mixes at gain 0 and the reverb's and filters' runs over silence "
                    "(the same sound: app/src/cpu/hot/mp3_silence.h). In-run A/B 974 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_mixer_silence_verify, false, "MPayne3",
                    "mpayne3_mixer_silence: run the original one-channel filter and interleaving on what is found silent "
                    "and look at what they left (a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::silence {
namespace {

// The mixer's thread alone writes them (a second one would only lose counts).
struct Count {
  uint64_t calls = 0, skipped = 0, checked = 0, bad = 0;
};
Count g_count[kKinds];
int64_t g_last_ms = 0;

void Report() {
  const auto share = [](Kind k) {
    const Count& c = g_count[k];
    return c.calls != 0 ? 100.0 * double(c.skipped) / double(c.calls) : 0.0;
  };
  REXLOG_INFO("[mpayne3_mixer_silence] left out: {:.1f} % of {} voice mixes, {:.1f} % of {} reverb channels, {:.1f} % of "
              "{} filter cascades, {:.1f} % of {} one-channel filters, {:.1f} % of {} interleavings",
              share(kMix), g_count[kMix].calls, share(kReverb), g_count[kReverb].calls, share(kCascade),
              g_count[kCascade].calls, share(kOnePole), g_count[kOnePole].calls, share(kInterleave),
              g_count[kInterleave].calls);
  if (VerifyOn())
    REXLOG_INFO("[mpayne3_mixer_silence] verify: {} one-channel filters compared, {} differ; {} interleavings compared, "
                "{} differ", g_count[kOnePole].checked, g_count[kOnePole].bad, g_count[kInterleave].checked,
                g_count[kInterleave].bad);
}

}  // namespace

bool On() {
  static const bool on = REXCVAR_GET(mpayne3_mixer_silence);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 974;
}

bool VerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_mixer_silence_verify);
  return on;
}

void Note(Kind kind, bool skipped) {
  Count& c = g_count[kind];
  c.skipped += skipped;
  // The clock is asked every 4,096th voice mix (about nine times a second).
  if ((++c.calls & 4095) != 0 || kind != kMix) return;
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (g_last_ms == 0) {
    g_last_ms = now;
  } else if (now - g_last_ms >= 60000) {
    g_last_ms = now;
    Report();
  }
}

void Verified(Kind kind, bool same) {
  Count& c = g_count[kind];
  ++c.checked;
  if (same) return;
  if (++c.bad <= 10)
    REXLOG_WARN("[mpayne3_mixer_silence] verify: {} found silent left something",
                kind == kOnePole ? "a one-channel filter" : "an interleaving");
}

}  // namespace mpayne3::silence
