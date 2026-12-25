// MPayne3-nx (2026-12-17): the change of level that also changes the disc, asked for while a movie is on screen.
//
// sub_821E9B10 (change of level) asks for the other disc itself when the level needs it: sub_821EE168 marks the "insert
// disc" screen as wanted, sub_821E7100 starts a loading screen, XamSwapDisc swaps, and sub_821EE410 waits until that
// screen says it is done (the byte 0x830DC091) and the streaming has nothing open. Only the "insert disc" states of a
// loading screen made after the mark set that byte (sub_82A31A80). While a movie plays (sub_822A4A10) sub_821E7100
// starts none: nobody sets the byte, and the game stays black for good. Here the swap is done at once, so there is
// nothing to insert: when no loading screen is up at the wait, or the one that is up is older than the mark, the byte is
// set before the wait, which then waits for the streaming alone. In every other case the game's own way is unchanged.
// docs/MPayne3-notes.md, "A disc change during a movie".
#include "renut_pch.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>

REXCVAR_DEFINE_BOOL(mpayne3_disc_movie_wait, true, "MPayne3",
                    "A change of level that also changes the disc while a movie is on screen goes on instead of waiting "
                    "for an \"insert disc\" screen that cannot come (the game's own wait never ends there). Every other "
                    "change of disc is the game's own. Off: the game's own wait always");

namespace {

constexpr uint32_t kScreenUp = 0x831CF98C;    // u8: a loading screen is up (sub_821EE480 sets it, sub_821ED648 reads it)
constexpr uint32_t kPromptDone = 0x830DC091;  // u8: the "insert disc" screen has had its answer

std::atomic<bool> g_up_at_mark{false};

}  // namespace

REX_EXTERN(__imp__sub_821EE168);
REX_EXTERN(__imp__sub_821EE410);

// The mark: "insert disc" is wanted (r3: the disc, 0 or 1).
REX_HOOK_RAW(sub_821EE168) {
  const bool up = REX_LOAD_U8(kScreenUp) != 0;
  g_up_at_mark.store(up, std::memory_order_relaxed);
  REXLOG_INFO("[disc] a change of level wants disc {} ({})", ctx.r3.u32 + 1,
              up ? "a loading screen is up already" : "no loading screen is up");
  __imp__sub_821EE168(ctx, base);
}

// The wait for its answer and for the streaming.
REX_HOOK_RAW(sub_821EE410) {
  const bool up = REX_LOAD_U8(kScreenUp) != 0;
  const bool nobody = !up || g_up_at_mark.load(std::memory_order_relaxed);
  if (nobody && REX_LOAD_U8(kPromptDone) == 0 && REXCVAR_GET(mpayne3_disc_movie_wait)) {
    REXLOG_INFO("[disc] no \"insert disc\" screen can come up ({}): the wait is for the streaming alone",
                up ? "the loading screen is older than the change" : "no loading screen");
    REX_STORE_U8(kPromptDone, 1);
  }
  __imp__sub_821EE410(ctx, base);
  REXLOG_INFO("[disc] the wait after the change of disc is over");
}
