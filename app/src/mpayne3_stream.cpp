// MPayne3-nx (2026-12-15): the keys and the log of the mixer's prefetches (app/src/cpu/hot/mp3_stream_prefetch.h).
#include "cpu/hot/mp3_stream_prefetch.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_mixer_prefetch, false, "MPayne3",
                    "The sound mixer's voices: the memory each one reads is prefetched while the one before it runs, from "
                    "the order of the last pass (timing only: app/src/cpu/hot/mp3_stream_prefetch.h). Off: two console runs "
                    "measured no gain. With it on, in-run A/B 976 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mpayne3_mixer_prefetch_ahead, 16, "MPayne3",
                     "mpayne3_mixer_prefetch: how many noted addresses ahead")
    .range(2, 128)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::stream {

Stream g_mixer;

bool MixerOn() {
  static const bool on = [] {
    g_mixer.ahead = uint32_t(std::clamp(REXCVAR_GET(mpayne3_mixer_prefetch_ahead), 2, 128));
    return REXCVAR_GET(mpayne3_mixer_prefetch);
  }();
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 976;
}

[[gnu::cold, gnu::noinline]] void MixerReport() {
  const Stream& s = g_mixer;
  REXLOG_INFO("[mpayne3_mixer_prefetch] {} voices walked, {} found where the last pass had them ({} looked up), {:.1f} "
              "notes a voice, {} ahead", s.marks, s.found, s.searched, double(s.head) / double(s.marks), s.ahead);
}

}  // namespace mpayne3::stream
