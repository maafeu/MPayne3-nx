// MPayne3-nx (2026-12-03): Max Payne 3's frame lock as a key (docs/MPayne3-notes.md, "Frame pacing").
//
// THE GAME
//   sub_821EE848 is RAGE's frame limiter. The thread that calls D3DDevice_Swap (through 0x82D9F108) calls it once a
//   frame. It reads the time base and, while the time since the last frame (the u64 at 0x831D1630, in 49.875 MHz
//   ticks) is under N/60 s - 3 ms, sleeps half the remaining milliseconds (sysIpcSleep, 0x82C65A38) and looks
//   again. N is the int at 0x830DC0F8; when N/60 - 3 ms is under zero there is no limit at all. It then stores
//   1 / max(frame time, 1 ms) at 0x831D15F4 and the time base at 0x831D1630.
//   In play N is 2: frames of 30.3 ms, which the Xbox 360's presentation interval then rounds up to 33.3 ms (one
//   frame every two vblanks). On the PC and the Switch the frames stay at 30.1-30.3 ms (33 fps): the game's own
//   pacing, not the renderer's (Renut's waits are about 6 ms a second). Found by sampling the PC build's thread
//   stacks (tools/pc_stack_sample.py): the Swap thread sleeps 78 % of the time in SleepEx under sub_821EE848.
//   sub_821EEF38 also passes N to sub_82D9F600, which keeps grcDevice's copy at 0x8317F688.
//
// THE KEY
//   mpayne3_frame_lock = -1 (the default): the game's own N, nothing is written. 0: no limit (the renderer's frames-
//   ahead limit and the display's vsync pace the game). 1: 60 fps. 2: 30 fps (what the game sets itself). When 0 or
//   more, the value is stored into N before each limiter call, so the game limits, and tells grcDevice, as if it had
//   been set that way. RAGE's update takes the measured frame time, so the game runs at its normal speed at 60.
//   Timing only: each frame is drawn as before, but more frames are drawn and shown, so it is not the exact
//   default; the user decides whether a toml turns it on.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include <atomic>
#include <cstdint>

REXCVAR_DEFINE_INT32(mpayne3_frame_lock, -1, "MPayne3",
                     "The game's frame limiter (sub_821EE848): -1 the game's own (30 fps), 0 no limit, 1 60 fps, "
                     "2 30 fps. Timing only; off (-1) by default");
// MPayne3-nx (2026-12-13): the profile report's console model line (sdk/src/ui/switch_perf.cpp reads this by name)
// asks set:sys for the product model, which Ryujinx's fork does not answer (ServiceNotImplementedException,
// ISystemSettingsServer 79: the run ends). false in the emulator's tomls keeps their logs; the console keeps true.
REXCVAR_DEFINE_BOOL(mpayne3_log_product_model, true, "MPayne3",
                    "The profile report's console model line (set:sys GetProductModel). false: left out (Ryujinx)");
// MPayne3-nx (2026-12-10): handheld's own value, so one toml can run docked at 60 (above 50 at 378 lines) and handheld
// at an even 30 (with mpayne3_swap_interval_handheld = 2). Looked at before each limiter call, so docking or undocking
// takes it at the next frame. -2 (the default): mpayne3_frame_lock in both modes, as before. The Switch only.
REXCVAR_DEFINE_INT32(mpayne3_frame_lock_handheld, -2, "MPayne3",
                     "The game's frame limiter in handheld mode (the Switch): -2 as mpayne3_frame_lock (the default), "
                     "-1 the game's own (30 fps), 0 no limit, 1 60 fps, 2 30 fps. Timing only");

namespace renut::gpu {
bool ConsoleDocked();  // renut_engine/gpu/render/surfaces.cpp: the console's mode, Reverse-NX obeyed
}

namespace {
constexpr uint32_t kFrameLockVa = 0x830DC0F8;  // N: frames are held to N/60 s - 3 ms

uint32_t LoadBe32(uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<volatile uint32_t*>(base + va));
}

void StoreBe32(uint8_t* base, uint32_t va, uint32_t v) {
  *reinterpret_cast<volatile uint32_t*>(base + va) = __builtin_bswap32(v);
}

// The game's own N, kept the first time a key writes it (-1: not written yet), so that a mode whose value is -1 puts
// it back after the other mode's value was stored.
std::atomic<int32_t> g_game_lock{-1};

int32_t LockForMode() {
  const int32_t lock = REXCVAR_GET(mpayne3_frame_lock);
#if defined(__SWITCH__)
  const int32_t handheld = REXCVAR_GET(mpayne3_frame_lock_handheld);
  if (handheld != -2) {
    const bool docked = renut::gpu::ConsoleDocked();
    static std::atomic<int> last_mode{-1};
    if (last_mode.exchange(docked ? 1 : 0) != (docked ? 1 : 0))
      REXLOG_INFO("[mpayne3_frame_lock] {} mode: the frame lock {}", docked ? "docked" : "handheld",
                  docked ? lock : handheld);
    if (!docked)
      return handheld;
  }
#endif
  return lock;
}
}  // namespace

namespace mpayne3::shadows {
void OnFrame(uint8_t* base);  // mpayne3_shadows.cpp (2026-12-11): mpayne3_shadow_far_m, once a frame
}
namespace mpayne3::physics {
void UpdateStepFlag();  // mpayne3_draw_through_physics.cpp (2026-12-15): its key and its A/B, once a frame
}

REX_EXTERN(__imp__sub_821EE848);
REX_HOOK_RAW(sub_821EE848) {
  mpayne3::shadows::OnFrame(base);
  mpayne3::physics::UpdateStepFlag();
  int32_t lock = LockForMode();
  if (lock < 0 && g_game_lock.load(std::memory_order_relaxed) >= 0)
    lock = g_game_lock.load(std::memory_order_relaxed);  // the other mode wrote N: the game's own back
  if (lock >= 0) {
    const uint32_t game = LoadBe32(base, kFrameLockVa);
    // N is a .data default of 2 that nothing in the game writes; anything outside 0..4 means this is not the word
    // (another build of the game): leave it alone and say so once.
    if (game > 4) {
      static std::atomic<bool> warned{false};
      if (!warned.exchange(true))
        REXLOG_WARN("[mpayne3_frame_lock] the word at {:08X} holds {}, not a frame lock: key ignored", kFrameLockVa,
                    game);
    } else if (game != uint32_t(lock)) {
      static std::atomic<bool> logged{false};
      if (!logged.exchange(true))
        REXLOG_INFO("[mpayne3_frame_lock] the game's frame lock {} set to {} (sub_821EE848: frames of at least "
                    "N/60 s - 3 ms)", game, lock);
      int32_t unset = -1;
      g_game_lock.compare_exchange_strong(unset, int32_t(game), std::memory_order_relaxed);
      StoreBe32(base, kFrameLockVa, uint32_t(lock));
    }
  }
  __imp__sub_821EE848(ctx, base);
}
