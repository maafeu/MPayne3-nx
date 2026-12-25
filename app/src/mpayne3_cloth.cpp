// MPayne3-nx (2026-12-15): the keys, the log and the verify check of app/src/cpu/hot/mp3_cloth_natives.h (the cloth's
// collision with a capsule, sub_82F75AC8; the copy is changed by tools/mp3_patch_cloth.py).
#include "cpu/hot/mp3_cloth_natives.h"

#include <rex/cvar.h>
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

REXCVAR_DEFINE_BOOL(mpayne3_cloth_capsule, true, "MPayne3",
                    "The cloth's collision with a capsule (sub_82F75AC8): four particles at a time, and no square root "
                    "or store where none of the four touches the capsule (exact: app/src/cpu/hot/mp3_cloth_natives.h). "
                    "In-run A/B 991 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_cloth_capsule_verify, false, "MPayne3",
                    "mpayne3_cloth_capsule: run it on a copy of the particles, let the original loops run and compare "
                    "the bytes (the first mismatches and a count every 60 s in the log). A check, slower; off by "
                    "default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::cloth {
namespace {
constexpr const char* kWhat[] = {"used", "a range across 0xE0000000", "the count", "a capsule that is not finite"};
std::atomic<bool> g_noted[4];
std::atomic<uint64_t> g_declined[4];
#if defined(__aarch64__)
// The cloth jobs run on several threads: the counts are shared, the copies each call's own.
std::atomic<uint64_t> g_calls, g_particles, g_passes, g_skipped, g_differ;
std::atomic<int> g_lines;
std::atomic<int64_t> g_last_ms;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
#endif
}  // namespace

bool CapsuleOn() {
  static const bool on = REXCVAR_GET(mpayne3_cloth_capsule);
  const int off = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed);
  return on && off != 991 && off != 990;  // 990: the round of 2026-12-15 together
}

bool CapsuleVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_cloth_capsule_verify);
  return on;
}

void CapsuleNote(int what, uint32_t n) {
  if (what != 0) g_declined[what].fetch_add(1, std::memory_order_relaxed);
  if (g_noted[what].load(std::memory_order_relaxed) || g_noted[what].exchange(true)) return;
  if (what == 0)
    REXLOG_INFO("[mpayne3_cloth_capsule] the first run of {} particles taken (sub_82F75AC8's patched copy runs{})", n,
                CapsuleVerifyOn() ? ", with mpayne3_cloth_capsule_verify: the original collides, compared" : "");
  else
    REXLOG_INFO("[mpayne3_cloth_capsule] a run of {} particles declined: {}; the original loops ran (logged once per "
                "reason)",
                n, kWhat[what]);
}

#if defined(__aarch64__)
[[gnu::cold, gnu::noinline]] void* CapsuleVerifyBegin(const uint8_t* particles, uint32_t n, const CapsuleArgs& c) {
  uint8_t* block = static_cast<uint8_t*>(std::malloc(16 * size_t(n)));
  if (!block) return nullptr;
  std::memcpy(block, particles, 16 * size_t(n));
  uint32_t skipped = 0;
  CapsuleRun(block, n, c, &skipped);
  g_passes.fetch_add((n + 3) / 4, std::memory_order_relaxed);
  g_skipped.fetch_add(skipped, std::memory_order_relaxed);
  return block;
}

[[gnu::cold, gnu::noinline]] void CapsuleVerifyEnd(const uint8_t* particles, uint32_t n, void* block) {
  const uint8_t* got = static_cast<const uint8_t*>(block);
  g_calls.fetch_add(1, std::memory_order_relaxed);
  g_particles.fetch_add(n, std::memory_order_relaxed);
  if (std::memcmp(particles, got, 16 * size_t(n)) != 0) {
    g_differ.fetch_add(1, std::memory_order_relaxed);
    if (g_lines.fetch_add(1) < 20) {
      uint32_t at = 0;
      while (std::memcmp(particles + 16 * at, got + 16 * at, 16) == 0) ++at;
      uint32_t a[4], b[4];
      std::memcpy(a, particles + 16 * at, 16);
      std::memcpy(b, got + 16 * at, 16);
      REXLOG_WARN("[mpayne3_cloth_capsule] verify: a run of {} particles differs, the first one {}: the original gives "
                  "{:08X} {:08X} {:08X} {:08X}, this {:08X} {:08X} {:08X} {:08X}",
                  n, at, __builtin_bswap32(a[0]), __builtin_bswap32(a[1]), __builtin_bswap32(a[2]),
                  __builtin_bswap32(a[3]), __builtin_bswap32(b[0]), __builtin_bswap32(b[1]), __builtin_bswap32(b[2]),
                  __builtin_bswap32(b[3]));
    }
  }
  std::free(block);
  const int64_t now = NowMs();
  int64_t last = g_last_ms.load(std::memory_order_relaxed);
  if (last == 0) {
    g_last_ms.compare_exchange_strong(last, now);
  } else if (now - last >= 60000 && g_last_ms.compare_exchange_strong(last, now)) {
    REXLOG_INFO("[mpayne3_cloth_capsule] verify: {} runs compared ({} particles; {} of {} passes of four touch "
                "nothing), {} differ; declined: {} range, {} count, {} not finite",
                g_calls.load(), g_particles.load(), g_skipped.load(), g_passes.load(), g_differ.load(),
                g_declined[1].load(), g_declined[2].load(), g_declined[3].load());
  }
}
#else
void* CapsuleVerifyBegin(const uint8_t*, uint32_t, const CapsuleArgs&) { return nullptr; }
void CapsuleVerifyEnd(const uint8_t*, uint32_t, void*) {}
#endif

}  // namespace mpayne3::cloth
