// MPayne3-nx (2026-12-04): hands the SDK the app's in-run A/B word, for switch_yield_ab_target
// (sdk/src/core/threading_posix.cpp, MaybeYield): in that target's off half a polling thread's backoff sleep becomes
// switch_yield_ab_us (0: a yield). Timing only: the guest sees the same results. Max Payne 3's D3D thread polls about
// 30 times a frame and takes about three backoff sleeps a frame (each about 0.23 ms on the console for the 100 us
// asked); the A/B measures whether those sleeps cost the frame. docs/MPayne3-notes.md, "The D3D thread's polling".

#include <atomic>

#if defined(SSASR_NO_AB) || !defined(__SWITCH__)
// No in-run A/B in this build: the SDK's pointer stays null and switch_yield_ab_target never acts. The PC build has
// no pointer at all (its threads come from threading_win.cpp, which has no MaybeYield backoff to time).
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu

extern "C" std::atomic<int>* g_rex_ab_off_ptr;

namespace {
struct YieldAbHookup {
  YieldAbHookup() { g_rex_ab_off_ptr = &banjo::renut_gpu::g_ab_off; }
};
const YieldAbHookup g_yield_ab_hookup;
}  // namespace
#endif
