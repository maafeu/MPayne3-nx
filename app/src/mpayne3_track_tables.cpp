// MPayne3-nx (2026-12-17): the animation track decoder's other loops (cpu/hot/mp3_track_tables.h), their key and the
// in-run A/B. A file of its own: the tables are constants of the program, and the decoder's callers keep their lines.
#include "cpu/hot/mp3_track_tables.h"

#include "cpu/hot/mp3_anim_natives.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_track_fast, true, "MPayne3",
                    "The animation track decoder's loops of 2026-12-17 (exact): the shortest keys several at a time from a "
                    "table, the others one by one without a branch that depends on the key "
                    "(app/src/cpu/hot/mp3_track_tables.h). Off: the first loop. In-run A/B 994")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_track_time, false, "MPayne3",
                    "Test: the first loop and mpayne3_track_fast's in turn, changed every 64 clips, each track's loop timed "
                    "(the CPU's 19.2 MHz counter); a line a minute with the ns a track by loop and by k")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::anim {

std::atomic<int32_t> g_track_most_k{-1};

namespace {
constexpr TrackTables kTables;
constexpr uint32_t kMostK = 19;  // TrackPlain's limit; a k above it stays with the first loop

// mpayne3_track_time: counter steps, tracks and keys by loop (0: the first one) and k.
constexpr uint32_t kTimedK = kMostK + 1;
std::atomic<int32_t> g_timed{-1};  // the loop in turn; -1: not timed
std::atomic<uint64_t> g_steps[2][kTimedK], g_tracks[2][kTimedK], g_keys[2][kTimedK], g_long[2];

uint64_t Now() {
#if defined(__aarch64__)
  uint64_t x;
  __asm__ volatile("mrs %0, cntpct_el0" : "=r"(x));  // (as libnx's armGetSystemTick; with cntvct_el0 the title died here)
  return x;
#else
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
double StepNs() {
#if defined(__aarch64__)
  uint64_t x;
  __asm__("mrs %0, cntfrq_el0" : "=r"(x));
  return 1e9 / double(x);
#else
  return 1.0;
#endif
}

void TimedReport() {
  const double ns = StepNs();
  for (int loop = 0; loop < 2; ++loop) {
    uint64_t steps = 0, tracks = 0, keys = 0;
    std::string by_k;
    for (uint32_t k = 0; k < kTimedK; ++k) {
      const uint64_t s = g_steps[loop][k].load(std::memory_order_relaxed);
      const uint64_t n = g_tracks[loop][k].load(std::memory_order_relaxed);
      steps += s;
      tracks += n;
      keys += g_keys[loop][k].load(std::memory_order_relaxed);
      if (n != 0) by_k += fmt::format(" k{}:{:.1f}", k, double(s) * ns / double(n));
    }
    if (tracks == 0) continue;
    REXLOG_INFO("[mpayne3_track] time, loop {}: {:.1f} ns a track over {} tracks, {:.1f} keys a track, {} left out (over "
                "20 us);{}", loop, double(steps) * ns / double(tracks), tracks, double(keys) / double(tracks),
                g_long[loop].load(std::memory_order_relaxed), by_k);
  }
}

void TimedTick() {  // (a clip's start)
  static std::atomic<uint32_t> clips{0};
  static std::atomic<int64_t> last_ms{0};
  const uint32_t n = clips.fetch_add(1, std::memory_order_relaxed);
  if ((n & 63) != 0) return;
  g_timed.store(int32_t(n / 64 % 2), std::memory_order_relaxed);
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t last = last_ms.load(std::memory_order_relaxed);
  if (now - last >= 60000 && last_ms.compare_exchange_strong(last, now) && last != 0) TimedReport();
}

[[gnu::always_inline]] inline uint32_t Reversed(uint32_t x, uint32_t n) {  // the low n bits (0 to 31) in reverse order
#if defined(__aarch64__)
  uint32_t r;
  __asm__("rbit %w0, %w1" : "=r"(r) : "r"(x));
#else
  uint32_t r = (x >> 1 & 0x55555555u) | (x & 0x55555555u) << 1;
  r = (r >> 2 & 0x33333333u) | (r & 0x33333333u) << 2;
  r = (r >> 4 & 0x0F0F0F0Fu) | (r & 0x0F0F0F0Fu) << 4;
  r = __builtin_bswap32(r);
#endif
  return r >> 1 >> (31 - n);
}
}  // namespace

void TrackLoopTick() {
  static const bool timed = REXCVAR_GET(mpayne3_track_time);
  static const bool fast = REXCVAR_GET(mpayne3_track_fast) || timed;
  if (timed) [[unlikely]]
    TimedTick();
  const int32_t most =
      fast && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 994 ? int32_t(kMostK) : -1;
  if (g_track_most_k.load(std::memory_order_relaxed) != most) g_track_most_k.store(most, std::memory_order_relaxed);
}

#if defined(__GNUC__) && !defined(__clang__)
[[gnu::hot]]
#endif
bool TrackDecodeFast(const uint8_t* keys, uint32_t pos, uint32_t value, uint32_t k, uint32_t last, uint32_t& prev,
                     uint32_t& next) {
  const auto word = [keys](uint32_t i) __attribute__((always_inline)) {
    uint32_t w;
    std::memcpy(&w, keys + (size_t(i) << 2), 4);
    return __builtin_bswap32(w);
  };
  const auto reverse = [](uint32_t x, uint32_t n) __attribute__((always_inline)) { return Reversed(x, n); };
  const auto fast = [&]() __attribute__((always_inline)) {
    return k <= TrackTables::kMost ? TrackShort(kTables, pos, value, k, last, kTrackMaxRun, word, reverse)
                                   : TrackPlain(pos, value, k, last, kTrackMaxRun, word, reverse);
  };
  const int32_t timed = g_timed.load(std::memory_order_relaxed);
  if (timed >= 0) [[unlikely]] {
    const uint64_t from = Now();
    const TrackRun r = timed == 1 ? fast() : TrackFirst(pos, value, k, last, kTrackMaxRun, word, reverse);
    const uint64_t steps = Now() - from;
    if (!r.ok) return false;
    prev = r.prev;
    next = r.next;
    if (double(steps) * StepNs() > 20000.0) {
      g_long[timed].fetch_add(1, std::memory_order_relaxed);
    } else {
      g_steps[timed][k].fetch_add(steps, std::memory_order_relaxed);
      g_tracks[timed][k].fetch_add(1, std::memory_order_relaxed);
      g_keys[timed][k].fetch_add(last + 1, std::memory_order_relaxed);
    }
    return true;
  }
  const TrackRun r = fast();
  if (!r.ok) return false;
  prev = r.prev;
  next = r.next;
  return true;
}

}  // namespace mpayne3::anim
