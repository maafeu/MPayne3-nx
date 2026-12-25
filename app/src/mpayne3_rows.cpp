// MPayne3-nx (2026-12-15): the rows of a linear texture copied into the upload buffer with a prefetch (timing only).
//
// The fire (chapter 10) plays a video of 1024x1024 with an alpha plane all the time: 2.5 MB of 8-bit planes go from guest
// memory to the upload buffer 30 times a second, through memcpy in ReadLevel (renut_engine/gpu/render/textures.cpp), on
// the render thread and the two untile helpers: 8.8 % of a core, 64 % of it on the one load of each new cache line. The
// copy waits for memory and nothing else. Here the lines are asked for before the copy gets to them: 1,280 bytes ahead
// into the second-level cache, which keeps more requests in flight than the first level's six, and 256 ahead into the
// first. The same bytes in the same places.
//
// mpayne3_linear_rows_prefetch (true); in-run A/B 972. A line every 60 s says what a KB took with and without.
#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SWITCH__)
#include <switch.h>
#else
#include <chrono>
#endif
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_linear_rows_prefetch, true, "MPayne3",
                    "The rows of a linear texture (a video's planes) copied into the upload buffer with a prefetch (timing "
                    "only: app/src/mpayne3_rows.cpp). In-run A/B 972 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::rows {
namespace {

std::atomic<uint64_t> g_ticks[2], g_bytes[2];
std::atomic<uint64_t> g_last{0};

uint64_t Now() {
#if defined(__SWITCH__)
  return armGetSystemTick();
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}
double Nanoseconds(uint64_t ticks) {
#if defined(__SWITCH__)
  return double(armTicksToNs(ticks));
#else
  return double(ticks) * 1.0e9 * std::chrono::steady_clock::period::num / std::chrono::steady_clock::period::den;
#endif
}

}  // namespace

// Asked once a level (or a band of one).
bool Ahead() {
  static const bool on = REXCVAR_GET(mpayne3_linear_rows_prefetch);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 972;
}

uint64_t Begin() { return Now(); }

void End(uint64_t begin, uint64_t bytes, bool ahead) {
  const uint64_t now = Now();
  g_ticks[ahead].fetch_add(now - begin, std::memory_order_relaxed);
  g_bytes[ahead].fetch_add(bytes, std::memory_order_relaxed);
  uint64_t last = g_last.load(std::memory_order_relaxed);
  if (last == 0) {
    g_last.compare_exchange_strong(last, now);
    return;
  }
  if (Nanoseconds(now - last) < 60.0e9 || !g_last.compare_exchange_strong(last, now)) return;
  const auto ns = [](int i) {
    const uint64_t b = g_bytes[i].load(std::memory_order_relaxed);
    return b ? Nanoseconds(g_ticks[i].load(std::memory_order_relaxed)) / (double(b) / 1024.0) : 0.0;
  };
  REXLOG_INFO("[mpayne3_rows] linear texture rows: with the prefetch {:.1f} MB, {:.0f} ns a KB; without {:.1f} MB, {:.0f} "
              "ns a KB",
              double(g_bytes[1].load(std::memory_order_relaxed)) / 1048576.0, ns(1),
              double(g_bytes[0].load(std::memory_order_relaxed)) / 1048576.0, ns(0));
}

void Copy(uint8_t* out, const uint8_t* in, size_t n, bool ahead) {
#if defined(__aarch64__)
  if (ahead && n >= 128) {
    for (; n >= 64; n -= 64, in += 64, out += 64) {
      __asm__ volatile("prfm pldl2strm, [%0, #1280]\n\tprfm pldl1strm, [%0, #256]" : : "r"(in));
      const uint8x16x4_t v = {vld1q_u8(in), vld1q_u8(in + 16), vld1q_u8(in + 32), vld1q_u8(in + 48)};
      vst1q_u8(out, v.val[0]);
      vst1q_u8(out + 16, v.val[1]);
      vst1q_u8(out + 32, v.val[2]);
      vst1q_u8(out + 48, v.val[3]);
    }
  }
#else
  (void)ahead;
#endif
  if (n != 0) std::memcpy(out, in, n);
}

}  // namespace mpayne3::rows
