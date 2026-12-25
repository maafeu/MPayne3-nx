// MPayne3-nx (2026-12-16): the hook, the keys, the log and the verify check of app/src/cpu/hot/mp3_cloth_triangle.h (the
// cloth's collision with a triangle, sub_82F76118). A hook of the app's own, not a machine copy: both callers that matter
// (sub_82F587E0's boxes, sub_82F58B48's meshes) run as recompiled and reach it through the hook, and a file of its own
// leaves the trained profile of every other file as it is.
#include "renut_pch.h"

#include "cpu/hot/mp3_cloth_triangle.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_cloth_triangle, true, "MPayne3",
                    "The cloth's collision with a triangle (sub_82F76118: boxes and meshes): four particles at a time "
                    "(exact: app/src/cpu/hot/mp3_cloth_triangle.h). In-run A/B 1002 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_cloth_triangle_verify, false, "MPayne3",
                    "mpayne3_cloth_triangle: run it on a copy of the particles, let the original run and compare the "
                    "bytes (the first mismatches and a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::cloth {
namespace {
constexpr const char* kWhy[] = {"", "a range across 0xE0000000", "the count", "particles over the cloth"};
std::atomic<bool> g_noted[4];
std::atomic<uint64_t> g_declined[4];
// The cloth jobs run on several threads: the counts are shared, the copies each call's own.
std::atomic<uint64_t> g_calls, g_particles, g_passes, g_behind, g_inside, g_moved, g_differ;
std::atomic<int> g_lines;
std::atomic<int64_t> g_last_ms;

bool TriangleOn() {
  static const bool on = REXCVAR_GET(mpayne3_cloth_triangle);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 1002;
}

bool TriangleVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_cloth_triangle_verify);
  return on;
}

[[gnu::cold, gnu::noinline]] void Note(int why, uint32_t n) {
  if (g_noted[why].exchange(true)) return;
  if (why == 0)
    REXLOG_INFO("[mpayne3_cloth_triangle] the first run of {} particles taken (sub_82F76118{})", n,
                TriangleVerifyOn() ? ", with mpayne3_cloth_triangle_verify: the original collides, compared" : "");
  else
    REXLOG_INFO("[mpayne3_cloth_triangle] a run of {} particles declined: {}; the original ran (logged once per reason)",
                n, kWhy[why]);
}

[[gnu::cold, gnu::noinline]] void VerifyEnd(const uint8_t* particles, uint32_t n, uint8_t* got, const TriangleCount& c) {
  g_calls.fetch_add(1, std::memory_order_relaxed);
  g_particles.fetch_add(n, std::memory_order_relaxed);
  g_passes.fetch_add(c.passes, std::memory_order_relaxed);
  g_behind.fetch_add(c.behind, std::memory_order_relaxed);
  g_inside.fetch_add(c.inside, std::memory_order_relaxed);
  g_moved.fetch_add(c.moved, std::memory_order_relaxed);
  if (std::memcmp(particles, got, 16 * size_t(n)) != 0) {
    g_differ.fetch_add(1, std::memory_order_relaxed);
    if (g_lines.fetch_add(1) < 20) {
      uint32_t at = 0;
      while (std::memcmp(particles + 16 * at, got + 16 * at, 16) == 0) ++at;
      uint32_t a[4], b[4];
      std::memcpy(a, particles + 16 * at, 16);
      std::memcpy(b, got + 16 * at, 16);
      REXLOG_WARN("[mpayne3_cloth_triangle] verify: a run of {} particles differs, the first one {}: the original gives "
                  "{:08X} {:08X} {:08X} {:08X}, this {:08X} {:08X} {:08X} {:08X}",
                  n, at, __builtin_bswap32(a[0]), __builtin_bswap32(a[1]), __builtin_bswap32(a[2]),
                  __builtin_bswap32(a[3]), __builtin_bswap32(b[0]), __builtin_bswap32(b[1]), __builtin_bswap32(b[2]),
                  __builtin_bswap32(b[3]));
    }
  }
  std::free(got);
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  int64_t last = g_last_ms.load(std::memory_order_relaxed);
  if (last == 0) {
    g_last_ms.compare_exchange_strong(last, now);
  } else if (now - last >= 60000 && g_last_ms.compare_exchange_strong(last, now)) {
    REXLOG_INFO("[mpayne3_cloth_triangle] verify: {} runs compared ({} particles; of {} passes of four {} have one behind "
                "the triangle, {} one inside it; {} particles moved), {} differ; declined: {} range, {} count, {} over "
                "the cloth",
                g_calls.load(), g_particles.load(), g_passes.load(), g_behind.load(), g_inside.load(), g_moved.load(),
                g_differ.load(), g_declined[1].load(), g_declined[2].load(), g_declined[3].load());
  }
}
}  // namespace
}  // namespace mpayne3::cloth

REX_EXTERN(__imp__sub_82F76118);
REX_HOOK_RAW(sub_82F76118) {
  using namespace mpayne3::cloth;
  if (!TriangleOn()) {
    __imp__sub_82F76118(ctx, base);
    return;
  }
  const uint32_t cloth = ctx.r3.u32, polygon = ctx.r5.u32, matrix = ctx.r6.u32;
  const int32_t from = REX_LOAD_D_U32(cloth, 148), end = REX_LOAD_D_U32(cloth, 156);
  if (from >= end) {
    ctx.fpscr.enableFlushMode();
    return;
  }
  uint32_t at, n;
  const int why = TriangleRange(cloth, ctx.r4.u32, from, end, &at, &n);
  if (!g_noted[why].load(std::memory_order_relaxed)) [[unlikely]] Note(why, uint32_t(end - from));
  if (why != 0) [[unlikely]] {
    g_declined[why].fetch_add(1, std::memory_order_relaxed);
    __imp__sub_82F76118(ctx, base);
    return;
  }
  ctx.fpscr.enableFlushMode();
  const auto raw = [&](uint32_t ea) -> uint8_t* { return reinterpret_cast<uint8_t*>(REX_RAW_ADDR(ea)); };
  uint8_t* const p = raw(at);
  if (TriangleVerifyOn()) [[unlikely]] {
    if (uint8_t* const got = static_cast<uint8_t*>(std::malloc(16 * size_t(n)))) {
      std::memcpy(got, p, 16 * size_t(n));
      TriangleCount c;
      TriangleRun<true>(raw, [](uint32_t) {}, at, n, polygon, matrix, got, &c);
      __imp__sub_82F76118(ctx, base);
      VerifyEnd(p, n, got, c);
      return;
    }
  }
  TriangleRun<false>(raw, [&](uint32_t ea) { REX_CARD(ea); }, at, n, polygon, matrix, p, nullptr);
}
