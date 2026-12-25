// MPayne3-nx (2026-12-15): the D3D thread plays its command list through the physics step instead of yielding until the
// step has ended (the key mpayne3_draw_through_physics). Timing only. What it changes, and why the game's flag is a
// courtesy and not a lock: tools/mp3_patch_physics_flag.py, which puts g_step_flag into the machine copy of the game's
// physics loop.
#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>

#include "renut_engine/gpu/banjo_renut_tuning.h"

REXCVAR_DEFINE_BOOL(mpayne3_draw_through_physics, false, "MPayne3",
                    "The game's D3D thread goes on with its command list while the main thread runs a physics step; off: "
                    "it yields until the step has ended, as the game has it. Timing only "
                    "(tools/mp3_patch_physics_flag.py). In-run A/B 986 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(MP3_RACE_PROBE)
#include "cpu/hot/mp3_race_probe.h"
static void MarkD3DThread() { g_mp3_probe_d3d = 1; }
#endif

namespace mpayne3::physics {

// ANDed into the byte the physics loop stores before a step (1: the game's own value; 0: "no step is running").
// One writer (UpdateStepFlag, once a frame), one reader (the loop): a plain byte.
uint8_t g_step_flag = 1;

// Once a frame, from the frame limiter's hook (mpayne3_frame_lock.cpp).
void UpdateStepFlag() {
#if defined(MP3_RACE_PROBE)
  MarkD3DThread();  // the limiter runs on the thread that swaps: the D3D thread
#endif
  static const bool on = [] {
    const bool key = REXCVAR_GET(mpayne3_draw_through_physics);
    if (key) REXLOG_INFO("[mpayne3_draw_through_physics] on: the D3D thread plays on through the physics steps");
    return key;
  }();
  g_step_flag = on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 986 ? 0 : 1;
}

}  // namespace mpayne3::physics

#if defined(MP3_RACE_PROBE)  // the PC build of cpu/hot/mp3_race_probe.h (what it asks is written there)
#include <immintrin.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "cpu/hot/mp3_race_probe.h"

REXCVAR_DEFINE_INT32(mpayne3_race_probe_us, 3000, "MPayne3",
                     "The race probe's build: how long the main thread waits after each physics step with the D3D "
                     "thread's accesses still recorded, in microseconds");

REXCVAR_DEFINE_BOOL(mpayne3_race_probe_always, false, "MPayne3",
                    "The race probe's control: the other threads' stores recorded all the time, not only in the steps; "
                    "the command lists the main thread writes and the D3D thread reads must then show up as shared");

volatile uint32_t g_mp3_probe_state = 0;
__thread uint32_t g_mp3_probe_d3d = 0;

namespace {
constexpr size_t kWords = size_t(1) << 23;  // 2^32 / 16 blocks, 32 a word
std::atomic<uint32_t>* Map() { return static_cast<std::atomic<uint32_t>*>(VirtualAlloc(nullptr, kWords * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)); }
std::atomic<uint32_t>* const g_r = Map();
std::atomic<uint32_t>* const g_w = Map();
std::atomic<uint32_t>* const g_s = Map();
struct Mark { uint32_t ea; uint32_t tid; void* ra; };
std::mutex g_mutex;
std::vector<Mark> g_reads, g_writes, g_own;
uint32_t g_main_tid = 0;

bool Set(std::atomic<uint32_t>* map, uint32_t ea) {
  const uint32_t b = ea >> 4, bit = 1u << (b & 31);
  if (map[b >> 5].load(std::memory_order_relaxed) & bit) return false;
  return !(map[b >> 5].fetch_or(bit, std::memory_order_relaxed) & bit);
}
bool Has(std::atomic<uint32_t>* map, uint32_t ea) { const uint32_t b = ea >> 4; return map[b >> 5].load(std::memory_order_relaxed) >> (b & 31) & 1; }
void Clear(std::atomic<uint32_t>* map, const std::vector<Mark>& v) { for (const Mark& m : v) map[m.ea >> 9].store(0, std::memory_order_relaxed); }

struct Group { uint64_t n = 0, main = 0; uint32_t r_ea = 0, w_ea = 0; };
std::map<std::pair<uint64_t, uint64_t>, Group> g_groups;
std::map<uint64_t, Group> g_physical;  // writes of a step to the physical views, by writer
uint64_t g_steps = 0, g_read_blocks = 0, g_write_blocks = 0, g_own_blocks = 0, g_shared = 0;
std::chrono::steady_clock::time_point g_last;

uint64_t Rva(void* ra) { return uint64_t(ra) - uint64_t(GetModuleHandleW(nullptr)); }
}  // namespace

[[gnu::noinline]] void mp3_probe_note_read(uint32_t ea) {
  if (!Set(g_r, ea)) return;
  std::lock_guard lock(g_mutex);
  g_reads.push_back({ea, 0, __builtin_return_address(0)});
}

[[gnu::noinline]] void mp3_probe_note_write(uint32_t ea) {
  if (g_mp3_probe_d3d) {
    if (!Set(g_s, ea)) return;
    std::lock_guard lock(g_mutex);
    g_own.push_back({ea, 0, __builtin_return_address(0)});
    return;
  }
  if (g_mp3_probe_state != 1 || !Set(g_w, ea)) return;
  std::lock_guard lock(g_mutex);
  g_writes.push_back({ea, GetCurrentThreadId(), __builtin_return_address(0)});
}

void mp3_probe_begin() {
  g_main_tid = GetCurrentThreadId();
  g_mp3_probe_state = 1;
}

void mp3_probe_end() {
  using namespace std::chrono;
  const bool always = REXCVAR_GET(mpayne3_race_probe_always);
  if (always) {  // the window runs from the end of one step to the end of the next: no wait
    g_mp3_probe_state = 0;
  } else {
  g_mp3_probe_state = 2;
  const auto until = steady_clock::now() + microseconds(REXCVAR_GET(mpayne3_race_probe_us));
  while (steady_clock::now() < until) _mm_pause();
  g_mp3_probe_state = 0;
  }
  std::this_thread::sleep_for(microseconds(1));
  std::lock_guard lock(g_mutex);
  std::unordered_map<uint32_t, const Mark*> by_block;
  for (const Mark& w : g_writes) {
    by_block[w.ea >> 4] = &w;
    if (w.ea >= 0xA0000000u || (w.ea >= 0x7F000000u && w.ea < 0x80000000u)) {
      Group& g = g_physical[Rva(w.ra)];
      ++g.n; g.main += w.tid == g_main_tid; g.w_ea = w.ea;
    }
  }
  for (const Mark& r : g_reads) {
    if (!Has(g_w, r.ea) || Has(g_s, r.ea)) continue;
    const auto it = by_block.find(r.ea >> 4);
    if (it == by_block.end()) continue;
    Group& g = g_groups[{Rva(r.ra), Rva(it->second->ra)}];
    ++g.n; g.main += it->second->tid == g_main_tid; g.r_ea = r.ea; g.w_ea = it->second->ea;
    ++g_shared;
  }
  ++g_steps; g_read_blocks += g_reads.size(); g_write_blocks += g_writes.size(); g_own_blocks += g_own.size();
  Clear(g_r, g_reads); Clear(g_w, g_writes); Clear(g_s, g_own);
  g_reads.clear(); g_writes.clear(); g_own.clear();
  if (always) g_mp3_probe_state = 1;
  const auto now = steady_clock::now();
  if (now - g_last < seconds(10)) return;
  g_last = now;
  REXLOG_INFO("[race probe] {} steps: {} blocks read by the D3D thread, {} written by the others in the steps, {} by the D3D "
              "thread; read and written by another: {} blocks, {} pairs of places; writers to physical memory: {}",
              g_steps, g_read_blocks, g_write_blocks, g_own_blocks, g_shared, g_groups.size(), g_physical.size());
  std::vector<std::pair<std::pair<uint64_t, uint64_t>, Group>> v(g_groups.begin(), g_groups.end());
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.n > b.second.n; });
  for (size_t i = 0; i < v.size() && i < 40; ++i)
    REXLOG_INFO("[race probe] pair {} reader +{:X} writer +{:X}: {} blocks ({} by the main thread), e.g. read {:08X} written {:08X}", i,
                v[i].first.first, v[i].first.second, v[i].second.n, v[i].second.main, v[i].second.r_ea, v[i].second.w_ea);
  for (const auto& [ra, g] : g_physical)
    REXLOG_INFO("[race probe] physical writer +{:X}: {} blocks ({} by the main thread), e.g. {:08X}", ra, g.n, g.main, g.w_ea);
}
#endif  // MP3_RACE_PROBE
