// MPayne3-nx (2026-12-11): the mirror reflection skipped, as a test key (docs/MPayne3-notes.md, "The mirror
// reflection's cost").
//
// THE GAME
//   RAGE's mirror reflection (CRenderPhaseMirrorReflection, vtable 0x8202BEA0) draws the scene reflected in one mirror
//   plane into a 640x360 target (MIRROR_RT) that the mirror surfaces (mirror.fxc) then read: in the docked fights
//   (level s_fashion, whose common:/data/levels/s_fashion/mirror.dat lists five horizontal planes, its mirrored
//   floors) 131 of a fight frame's 1,327 draws (run FD90), up to 166 a frame in the heaviest 10 s blocks.
//   Once a frame sub_82406290 (called by sub_821EA5F0) picks the plane: it clears the bytes 0x8334CEF5 and 0x8334CEF6,
//   finds the plane in the camera's view among the level's (the list at 0x8334CF68; sub_82405D90 / sub_82405F58) and
//   copies its record to 0x830F04A0; when there is none it sets 0x8334CEF5 = 1, "no mirror this frame". The phase's
//   draw-list function (sub_824D5220, vtable slot 4) and its update (sub_824D5CD0, slot 6) do nothing then (they need
//   0x8334CEF4 set and 0x8334CEF5 clear), and the other readers of the byte (sub_8229D460, sub_82405718,
//   sub_824EDE50) see the game's own no-mirror state.
//
// THE KEY
//   mpayne3_mirror_skip = false (the default): the hook only calls the game's function. true: after the game's pick,
//   0x8334CEF5 is set to 1, so the frame has no mirror reflection, as when the camera sees no mirror plane; with the
//   in-run A/B's target 996 only in its on half (the off half is the game's). A measuring key: it changes the picture
//   (the mirrored floors lose their reflection), so it stays off; what to do with the result is the user's decision.
//   The byte is written on the game's own thread, right after the game's own write of it.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include <atomic>
#include <cstdint>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_mirror_skip, false, "MPayne3",
                    "Measuring only: no mirror reflection (the game's own no-mirror state each frame, as when the "
                    "camera sees no mirror plane). Changes the picture (the mirrored floors lose their reflection). "
                    "In-run A/B 996 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {
constexpr uint32_t kNoMirrorVa = 0x8334CEF5;  // 1: no mirror plane this frame (sub_82406290)
constexpr int kAbTarget = 996;
constexpr uint32_t kLogEvery = 3000;  // calls (about a minute at 50 fps)

// sub_82406290's thread only.
struct Counts {
  uint32_t calls = 0, game_mirror = 0, skipped = 0;
};
Counts g_counts;
}  // namespace

REX_EXTERN(__imp__sub_82406290);
REX_HOOK_RAW(sub_82406290) {
  __imp__sub_82406290(ctx, base);
  static const bool skip = REXCVAR_GET(mpayne3_mirror_skip);
  if (!skip)
    return;
  volatile uint8_t* no_mirror = base + kNoMirrorVa;
  const bool game_mirror = *no_mirror == 0;
  const bool on = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != kAbTarget;
  ++g_counts.calls;
  if (game_mirror) {
    ++g_counts.game_mirror;
    if (on) {
      *no_mirror = 1;
      ++g_counts.skipped;
    }
  }
  static bool said = false;
  if (!said) {
    said = true;
    REXLOG_INFO("[mpayne3_mirror_skip] on: no mirror reflection (A/B 996: the game's in its off half)");
  }
  if (g_counts.calls == kLogEvery) {
    REXLOG_INFO("[mpayne3_mirror_skip] the last {} frames: the game chose a mirror plane in {}, skipped in {}",
                kLogEvery, g_counts.game_mirror, g_counts.skipped);
    g_counts = Counts{};
  }
}
