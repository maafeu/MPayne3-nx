// MPayne3-nx (2026-12-14): the keys, the log and the verify check of app/src/cpu/hot/mp3_anim_natives.h (the
// animation track decoder as one native loop; tools/mp3_patch_track.py puts it in front of the generated decoder).
#include "cpu/hot/mp3_anim_natives.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <fmt/format.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

REXCVAR_DEFINE_BOOL(mpayne3_track_native, true, "MPayne3",
                    "The animation track decoder (app/src/cpu/hot/mp3_anim_natives.h): one native loop that keeps 64 "
                    "bits of the key stream in a register, in front of the generated decoder's 17 copies of its loop "
                    "(exact). Off: the generated decoder runs every call")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_track_verify, false, "MPayne3",
                    "mpayne3_track_native: also run the generated decoder for every call and compare the two floats' "
                    "bits and the stack slot (the first mismatches and a count every 60 s in the log). A check, "
                    "slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::anim {

uint8_t g_track_state = 0;

namespace {
std::mutex g_init_mutex;
std::atomic<uint64_t> g_calls{0};
std::atomic<uint64_t> g_keys{0};
std::atomic<uint64_t> g_declined{0};
std::atomic<uint64_t> g_mismatched{0};
std::atomic<uint64_t> g_k_seen[33];
std::atomic<uint32_t> g_mismatch_lines{0};
std::atomic<int64_t> g_last_ms{0};

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

uint8_t Reverse8(uint8_t b) {
  uint8_t r = 0;
  for (int i = 0; i < 8; ++i)
    if (b & (1u << i)) r |= uint8_t(0x80u >> i);
  return r;
}
}  // namespace

bool& TrackInside() {
  thread_local bool inside = false;
  return inside;
}

uint8_t TrackInit(const uint8_t* rev) {
  std::lock_guard<std::mutex> lock(g_init_mutex);
  if (g_track_state != 0)
    return g_track_state;
  uint8_t state = REXCVAR_GET(mpayne3_track_native) ? 2 : 1;
  if (state == 2) {
    int bad = 0;
    for (int i = 0; i < 256; ++i)
      if (rev[i] != Reverse8(uint8_t(i))) ++bad;
    if (bad) {
      REXLOG_ERROR("[mpayne3_track] the reversal table differs from the 8-bit reversal in {} bytes: the native "
                   "decoder stays off",
                   bad);
      state = 1;
    }
  }
  if (state == 2 && REXCVAR_GET(mpayne3_track_verify))
    state = 3;
  REXLOG_INFO("[mpayne3_track] the animation track decoder: {}",
              state == 1 ? "the generated one (mpayne3_track_native off or declined)"
              : state == 2 ? "native (mpayne3_track_native)"
                           : "native, verified against the generated one on every call (mpayne3_track_verify)");
  g_last_ms.store(NowMs(), std::memory_order_relaxed);
  __atomic_store_n(&g_track_state, state, __ATOMIC_RELEASE);
  return state;
}

void TrackVerify(uint32_t track, uint32_t frame, uint32_t k, uint32_t keys, bool declined, const uint32_t want[3],
                 const uint32_t got[3]) {
  g_calls.fetch_add(1, std::memory_order_relaxed);
  g_k_seen[k > 32 ? 32 : k].fetch_add(1, std::memory_order_relaxed);
  if (declined) {
    g_declined.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_keys.fetch_add(keys, std::memory_order_relaxed);
    if (want[0] != got[0] || want[1] != got[1] || want[2] != got[2]) {
      g_mismatched.fetch_add(1, std::memory_order_relaxed);
      if (g_mismatch_lines.fetch_add(1, std::memory_order_relaxed) < 12)
        REXLOG_ERROR("[mpayne3_track] verify: MISMATCH track {:08X} frame {} k {}: the generated decoder "
                     "{:08X} {:08X} slot {:08X}, the native {:08X} {:08X} slot {:08X}",
                     track, frame, k, want[0], want[1], want[2], got[0], got[1], got[2]);
    }
  }
  const int64_t now = NowMs();
  int64_t last = g_last_ms.load(std::memory_order_relaxed);
  if (now - last >= 60000 && g_last_ms.compare_exchange_strong(last, now, std::memory_order_relaxed)) {
    std::string ks;
    for (int i = 0; i <= 32; ++i) {
      const uint64_t n = g_k_seen[i].load(std::memory_order_relaxed);
      if (n) ks += fmt::format(" k{}:{}", i, n);
    }
    const uint64_t calls = g_calls.load(std::memory_order_relaxed);
    const uint64_t keys_all = g_keys.load(std::memory_order_relaxed);
    REXLOG_INFO("[mpayne3_track] verify: {} calls, {} keys ({:.1f} a call), {} mismatched, {} declined;{}", calls,
                keys_all, calls ? double(keys_all) / double(calls) : 0.0, g_mismatched.load(std::memory_order_relaxed),
                g_declined.load(std::memory_order_relaxed), ks);
  }
}

}  // namespace mpayne3::anim
