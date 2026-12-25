// MPayne3-nx (2026-12-15): the keys, the log and the verify check of the mixer's filter cascade
// (app/src/cpu/hot/mp3_filter_natives.h has the description and what is declined; the copy is changed by
// tools/mp3_patch_filter.py).
#include "cpu/hot/mp3_filter_natives.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_filter_cascade, true, "MPayne3",
                    "The audio mixer's filter cascade: up to six channels side by side instead of one after the other "
                    "(exact: app/src/cpu/hot/mp3_filter_natives.h). In-run A/B 977 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_filter_cascade_verify, false, "MPayne3",
                    "mpayne3_filter_cascade: run on a copy of the channels, let the original run and compare every sample "
                    "and state (the first mismatches and a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::filter {
namespace {

constexpr const char* kWhat[] = {"used", "its ranges overlap or one crosses 0xE0000000", "the sample or channel count"};
std::atomic<bool> g_noted[3];
std::atomic<uint64_t> g_declined[3];

#if defined(__aarch64__) || defined(__FMA__)
// The verify mode's copies (one thread at a time runs the filter; each has its own).
struct Check {
  CascadeJob game, copy;
  const uint8_t* obj = nullptr;
  alignas(16) uint8_t io[kFilterMaxChannels][4 * kFilterMaxN];
  uint64_t calls = 0, samples = 0, bad = 0, two = 0, quiets = 0;
  bool quiet = false;  // the copy was left as it was (mp3_silence.h)
  uint32_t logged = 0;
  int64_t last_ms = 0;
};
Check* MyCheck() {
  static thread_local Check* const c = new Check;
  return c;
}
#endif

}  // namespace

bool CascadeOn() {
  static const bool on = REXCVAR_GET(mpayne3_filter_cascade);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 977;
}

bool CascadeVerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_filter_cascade_verify);
  return on;
}

void CascadeNote(int what, uint32_t n) {
  if (what != 0) g_declined[what].fetch_add(1, std::memory_order_relaxed);
  if (g_noted[what].load(std::memory_order_relaxed) || g_noted[what].exchange(true)) return;
  if (what == 0)
    REXLOG_INFO("[mpayne3_filter_cascade] the first call of {} samples a channel taken{}", n,
                CascadeVerifyOn() ? ", with mpayne3_filter_cascade_verify: the original's output, compared" : "");
  else
    REXLOG_INFO("[mpayne3_filter_cascade] a call of {} samples a channel declined: {}; the original statements ran "
                "(logged once per reason)", n, kWhat[what]);
}

[[gnu::cold, gnu::noinline]] bool CascadeRangesApart(uint32_t obj, uint32_t io, uint32_t bytes) {
  const auto ok = [](uint32_t ea, uint32_t size) {
    const uint64_t end = uint64_t(ea) + size;
    return end <= 0x100000000ull && !(ea < 0xE0000000u && end > 0xE0000000ull);
  };
  if (!ok(obj, 288) || !ok(io, bytes)) return false;
  const auto phys = [](uint32_t ea) { return ea >= 0xA0000000u ? ea & 0x1FFFFFFFu : ea; };
  const uint64_t a = phys(obj), b = phys(io);
  return a + 288 <= b || b + bytes <= a;
}

#if defined(__aarch64__) || defined(__FMA__)
[[gnu::cold, gnu::noinline]] void CascadeVerifyBegin(const CascadeJob& j, const uint8_t* obj) {
  Check& c = *MyCheck();
  c.game = j;
  c.copy = j;
  c.obj = obj;
  for (uint32_t k = 0; k < j.channels; ++k) {
    std::memcpy(c.io[k], j.io[k], 4 * size_t(j.n));
    c.copy.io[k] = c.io[k];
  }
  c.quiet = ::mpayne3::silence::On() && CascadeSilent(c.copy);
  c.quiets += c.quiet;
  if (!c.quiet) CascadeAll(c.copy);
}

[[gnu::cold, gnu::noinline]] void CascadeVerifyEnd() {
  Check& c = *MyCheck();
  ++c.calls;
  c.two += c.game.two;
  c.samples += uint64_t(c.game.n) * c.game.channels;
  uint32_t bad = 0;  // bits 0-5 a channel's samples, 8-11 a state row
  for (uint32_t k = 0; k < c.game.channels; ++k) {
    if (c.quiet ? !::mpayne3::silence::SameButZeroSigns(c.game.io[k], c.copy.io[k], 4 * c.game.n)
                : std::memcmp(c.game.io[k], c.copy.io[k], 4 * size_t(c.game.n)) != 0)
      bad |= 1u << k;
    for (int s = 0; s < 4; ++s) {
      uint32_t u, v;
      std::memcpy(&u, c.obj + kFilterState[s] + 4 * k, 4);
      std::memcpy(&v, &c.copy.state[s][k], 4);
      if (((__builtin_bswap32(u) ^ v) & (c.quiet ? 0x7FFFFFFFu : 0xFFFFFFFFu)) != 0) bad |= 1u << (8 + s);
    }
  }
  if (bad != 0) {
    ++c.bad;
    if (c.logged++ < 20)
      REXLOG_WARN("[mpayne3_filter_cascade] verify: a call of {} samples in {} channels differs (mask {:04X}: 0-5 the "
                  "channels' samples, 8-11 the states)", c.game.n, c.game.channels, bad);
  }
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  if (c.last_ms == 0) {
    c.last_ms = now;
  } else if (now - c.last_ms >= 60000) {
    c.last_ms = now;
    REXLOG_INFO("[mpayne3_filter_cascade] verify: {} calls compared ({} of two stages, {} silent, left out), {} samples, "
                "{} calls differ; declined: {} ranges, {} sizes", c.calls, c.two, c.quiets, c.samples, c.bad, g_declined[1].load(),
                g_declined[2].load());
  }
}
#else
void CascadeVerifyEnd() {}
#endif

}  // namespace mpayne3::filter
