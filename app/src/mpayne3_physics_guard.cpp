// MPayne3-nx (2026-12-13): the key, the log and the record of destructions of app/src/cpu/hot/mp3_physics_guard.h
// (a collision pair that holds a destroyed ragdoll collider is skipped; run DY_dk3's crash in the checkpoint's reload).
//
// The record: rage::phArticulatedCollider's deleting destructor (sub_82F43990, reached only through the vtable, so its
// hook sees every destruction) notes the collider, the time, the guest thread and the host return addresses on the
// stack (the generated code keeps no guest link register, so a guest backtrace would say nothing). The first
// destruction on each guest thread is logged once; when the guard meets a dead collider, its line says when and on
// which thread that collider was destroyed, so the log tells a race with a running collision pass (destroyed during
// it) from a pair the game failed to drop (destroyed long before). rage::phSimulator's update (sub_82F0AED8, its
// vtable's slot 4: the collision pass and the wait for its jobs) is hooked too: which thread runs it, and each
// destruction notes whether another thread was inside it then (counted, the first ones logged, a summary a minute).
// Run PG_1 (2026-12-13, 26 min of the fights' retries): every destruction on the main thread, from NaturalMotion's
// wrapper (sub_82E95368); no dead pair.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/bad_call.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xthread.h>

#include "cpu/hot/mp3_bound_guard.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#if REX_PLATFORM_SWITCH
#include <switch.h>
extern "C" void RexCrashNote(const char* text);  // a line for rex_crash.log (sdk/src/core/exception_handler_switch.cpp)
extern "C" bool RexCrashReadable(const void* address, size_t bytes);
extern "C" char _start;  // the image's first byte (the crash report's base)
#endif

REXCVAR_DEFINE_BOOL(mpayne3_physics_dead_pair_skip, true, "MPayne3",
                    "A collision pair whose collider is a destroyed ragdoll collider (or no collider) is skipped "
                    "instead of run (app/src/cpu/hot/mp3_physics_guard.h): the game would crash on it (run DY_dk3, "
                    "the checkpoint's reload) or work from freed memory. Live colliders are never flagged, so a "
                    "normal frame is unchanged. Off: the pair runs as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mpayne3_physics_dead_bound_skip, true, "MPayne3",
                    "A collision query's test against a shape that is gone (destroyed, or its memory damaged) is no hit, "
                    "and one that goes in the middle of the test gives material 0 (app/src/cpu/hot/mp3_bound_guard.h): "
                    "the game would stop there (a tester's crash in release 0.2.1). Live shapes are never flagged, so a "
                    "normal frame is unchanged. Off: as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mpayne3_physics_dead_bound_test, 0, "MPayne3",
                     "Test runs only: makes a shape look gone about once a second. 1: before its test begins; 2: in the "
                     "middle of the test (with mpayne3_physics_dead_bound_skip off the game then stops, as in the "
                     "tester's crash). 0: off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::physics {
namespace {
constexpr int kReturns = 12;
constexpr uint32_t kRing = 256;

struct Destruction {
  std::atomic<uint32_t> collider{0};
  uint32_t thread_id = 0;
  uint32_t thread_start = 0;
  bool main_thread = false;
  uint32_t sim_thread = 0;  // the guest thread inside rage::phSimulator's update at that moment (0: none)
  int64_t ns = 0;
  int returns = 0;
  uint32_t ret[kReturns] = {};
};
Destruction g_ring[kRing];
std::atomic<uint64_t> g_destroyed{0};
std::atomic<uint64_t> g_destroyed_in_update{0};      // while another thread was inside the simulator's update
std::atomic<uint32_t> g_in_update_lines{0};
// rage::phSimulator's update (vtable 0x82100FC4 slot 4, sub_82F0AED8): it runs the collision pass and waits for its
// jobs (sub_82F19A00 -> sub_82F16428). Which guest thread is inside it now (0: none), and the first one seen.
std::atomic<uint32_t> g_sim_thread{0};
std::atomic<uint32_t> g_sim_thread_noted{0};
std::atomic<int64_t> g_destroyed_summary_ms{0};
std::atomic<uint64_t> g_dead_pairs{0};
std::atomic<uint32_t> g_dead_lines{0};
std::atomic<int64_t> g_dead_summary_ms{0};
constexpr int kThreadsNoted = 16;
std::atomic<uint32_t> g_threads_noted[kThreadsNoted];

int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Host return addresses on this thread's stack above the caller (as the crash report's scan): image offsets.
int StackReturns(uint32_t* out, int max) {
#if REX_PLATFORM_SWITCH
  static uint64_t text_lo = 0, text_hi = 0;
  const uint64_t image = reinterpret_cast<uint64_t>(&_start);
  if (text_hi == 0) {
    MemoryInfo mi;
    u32 pi = 0;
    if (R_FAILED(svcQueryMemory(&mi, &pi, image))) return 0;
    text_lo = mi.addr;
    text_hi = mi.addr + mi.size;
  }
  const uint64_t sp = reinterpret_cast<uint64_t>(__builtin_frame_address(0));
  MemoryInfo mi;
  u32 pi = 0;
  if (R_FAILED(svcQueryMemory(&mi, &pi, sp)) || !(mi.perm & Perm_R)) return 0;
  const uint64_t end = std::min<uint64_t>(sp + 6144, mi.addr + mi.size);
  int n = 0;
  for (uint64_t p = (sp + 7) & ~uint64_t(7); p + 8 <= end && n < max; p += 8) {
    const uint64_t v = *reinterpret_cast<const uint64_t*>(p);
    if (v >= text_lo && v < text_hi) out[n++] = uint32_t(v - image);
  }
  return n;
#else
  (void)out;
  (void)max;
  return 0;
#endif
}

std::string Returns(const uint32_t* ret, int n) {
  std::string s;
  for (int i = 0; i < n; ++i) s += fmt::format(" {:x}", ret[i]);
  return s.empty() ? std::string(" (none read)") : s;
}

std::string ThreadText(uint32_t id, uint32_t start, bool main) {
  return fmt::format("{:08X} (start {:08X}{})", id, start, main ? ", the main thread" : "");
}

void NoteDestruction(uint32_t collider) {
  auto* t = rex::system::XThread::GetCurrentThread();
  const uint32_t id = t ? t->thread_id() : 0;
  const uint32_t start = t ? t->creation_params()->start_address : 0;
  const bool main = t && t->main_thread();
  const uint64_t k = g_destroyed.fetch_add(1, std::memory_order_relaxed);
  Destruction& d = g_ring[k % kRing];
  d.collider.store(0, std::memory_order_relaxed);  // readers skip an entry being written
  d.thread_id = id;
  d.thread_start = start;
  d.main_thread = main;
  d.ns = NowNs();
  d.returns = StackReturns(d.ret, kReturns);
  const uint32_t sim = g_sim_thread.load(std::memory_order_acquire);  // id + 1, 0: none
  d.sim_thread = sim;
  d.collider.store(collider, std::memory_order_release);
  if (sim != 0 && sim != id + 1) {
    const uint64_t during = g_destroyed_in_update.fetch_add(1, std::memory_order_relaxed) + 1;
    if (g_in_update_lines.fetch_add(1, std::memory_order_relaxed) < 6)
      REXLOG_WARN("[mpayne3_physics] ragdoll collider {:08X} destroyed on guest thread {} while guest thread {:08X} "
                  "is inside the physics simulator's update (sub_82F0AED8: its collision pass); {} so far; host "
                  "returns (image offsets):{}",
                  collider, ThreadText(id, start, main), sim - 1, during, Returns(d.ret, d.returns));
  }
  {
    const int64_t ms = d.ns / 1000000;
    int64_t last = g_destroyed_summary_ms.load(std::memory_order_relaxed);
    if (last == 0) {
      g_destroyed_summary_ms.compare_exchange_strong(last, ms);
    } else if (ms - last >= 60000 && g_destroyed_summary_ms.compare_exchange_strong(last, ms)) {
      REXLOG_INFO("[mpayne3_physics] {} ragdoll colliders destroyed so far, {} of them while another thread was inside "
                  "the physics simulator's update; {} collision pairs with a dead collider",
                  k + 1, g_destroyed_in_update.load(std::memory_order_relaxed),
                  g_dead_pairs.load(std::memory_order_relaxed));
    }
  }
  for (auto& slot : g_threads_noted) {
    uint32_t seen = slot.load(std::memory_order_relaxed);
    if (seen == id + 1) return;
    if (seen == 0 && slot.compare_exchange_strong(seen, id + 1)) {
      REXLOG_INFO("[mpayne3_physics] ragdoll colliders destroyed on guest thread {} (the first: {:08X}); host returns "
                  "(image offsets):{}",
                  ThreadText(id, start, main), collider, Returns(d.ret, d.returns));
      return;
    }
    if (slot.load(std::memory_order_relaxed) == id + 1) return;
  }
}
}  // namespace

bool DeadColliderPair(uint32_t pair, uint32_t collider, uint32_t vtable, uint32_t type) {
  static const bool on = REXCVAR_GET(mpayne3_physics_dead_pair_skip);
  const uint64_t count = g_dead_pairs.fetch_add(1, std::memory_order_relaxed) + 1;
  if (g_dead_lines.fetch_add(1, std::memory_order_relaxed) < 12) {
    auto* t = rex::system::XThread::GetCurrentThread();
    const int64_t now = NowNs();
    std::string when = "not among the last 256 ragdoll colliders destroyed";
    const uint64_t total = g_destroyed.load(std::memory_order_relaxed);
    for (uint64_t i = 0; i < std::min<uint64_t>(total, kRing); ++i) {
      const Destruction& d = g_ring[(total - 1 - i) % kRing];
      if (d.collider.load(std::memory_order_acquire) != collider) continue;
      when = fmt::format("destroyed {:.1f} ms before on guest thread {} ({}); host returns (image offsets):{}",
                         double(now - d.ns) / 1e6, ThreadText(d.thread_id, d.thread_start, d.main_thread),
                         d.sim_thread == 0 ? std::string("no thread inside the simulator's update then")
                                           : fmt::format("guest thread {:08X} inside the simulator's update then",
                                                         d.sim_thread - 1),
                         Returns(d.ret, d.returns));
      break;
    }
    REXLOG_WARN("[mpayne3_physics] collision pair {:08X} holds collider {:08X} with vtable {:08X} and type {}: not a "
                "live collider ({}); on guest thread {}; {}",
                pair, collider, vtable, type, on ? "the pair skipped" : "mpayne3_physics_dead_pair_skip off: it runs",
                t ? ThreadText(t->thread_id(), t->creation_params()->start_address, t->main_thread()) : "?", when);
  } else {
    const int64_t ms = NowNs() / 1000000;
    int64_t last = g_dead_summary_ms.load(std::memory_order_relaxed);
    if (ms - last >= 10000 && g_dead_summary_ms.compare_exchange_strong(last, ms))
      REXLOG_WARN("[mpayne3_physics] {} collision pairs with a dead collider so far ({})", count,
                  on ? "skipped" : "run");
  }
  return on;
}
}  // namespace mpayne3::physics

// ---- A collision shape that is gone (2026-12-29; app/src/cpu/hot/mp3_bound_guard.h) ----
namespace mpayne3::physics {
constinit thread_local uint32_t g_query_bound = 0;
constinit bool g_bound_test = false;

namespace {
std::atomic<uint64_t> g_gone_bounds{0};
std::atomic<uint32_t> g_gone_lines{0};
std::atomic<int64_t> g_gone_summary_ms{0};

bool DeadBoundSkip() {
  static const bool on = REXCVAR_GET(mpayne3_physics_dead_bound_skip);
  return on;
}

const char* GoneText(uint32_t vtable) {
  if (!BoundGone(vtable)) return "a live shape's by now";
  switch (vtable) {
    case 0: return "none";
    case 0x82100C1C:  // rage::phBoundBase's
    case 0x820E6948:  // rage::pgBase's
    case 0x820018C4:  // rage::datBase's
      return "a base class's: the shape was destroyed";
    case 0x82100CC4: return "rage::phBound's own: the shape was destroyed, or is being made";
    default: return "no shape's: its memory is used again or damaged";
  }
}

void NoteGone(uint32_t bound, uint32_t vtable, bool during) {
  const uint64_t count = g_gone_bounds.fetch_add(1, std::memory_order_relaxed) + 1;
  if (g_gone_lines.fetch_add(1, std::memory_order_relaxed) < 12) {
    auto* t = rex::system::XThread::GetCurrentThread();
    const std::string line = fmt::format(
        "[mpayne3_physics] a collision query {} shape {:08X}, whose vtable is {:08X} ({}): {}; on guest thread {}",
        during ? "was testing" : "came to", bound, vtable, GoneText(vtable),
        !DeadBoundSkip() ? "mpayne3_physics_dead_bound_skip off: it goes on" : during ? "material 0 given" : "no hit",
        t ? ThreadText(t->thread_id(), t->creation_params()->start_address, t->main_thread()) : "?");
    REXLOG_WARN("{}", line);
#if REX_PLATFORM_SWITCH
    if (count <= 2) RexCrashNote(line.c_str());
#endif
  } else {
    const int64_t ms = NowNs() / 1000000;
    int64_t last = g_gone_summary_ms.load(std::memory_order_relaxed);
    if (ms - last >= 10000 && g_gone_summary_ms.compare_exchange_strong(last, ms))
      REXLOG_WARN("[mpayne3_physics] {} collision queries of a shape that was gone so far", count);
  }
}

// ---- mpayne3_physics_dead_bound_test: a shape now and then given a copy of its class's vtable, outside the classes' range and
// with slot 19 as the tester's crash had it (no function), put back at the thread's next query. Every other slot stays, since
// the same shapes are used outside the queries too (run bg2: rage::phBound's own vtable, whose slot 18 is 0, stopped there). ----
constexpr uint32_t kNoFunction = 0x3E9A1CAC;
constexpr uint32_t kVtableWords = 32;  // the longest of the polyhedron classes has 26 slots
std::atomic<int64_t> g_test_next_ms{0};
thread_local uint32_t t_test_bound = 0, t_test_vtable = 0;

void StoreWord(uint8_t* base, uint32_t address, uint32_t value) {
  const uint32_t word = __builtin_bswap32(value);
  std::memcpy(base + address, &word, 4);
}

void TestPutBack(uint8_t* base) {
  if (t_test_bound == 0) return;
  StoreWord(base, t_test_bound, t_test_vtable);
  t_test_bound = 0;
}

int TestMode() {
  static const int mode = REXCVAR_GET(mpayne3_physics_dead_bound_test);
  return mode;
}

uint32_t TestVtable(uint8_t* base, uint32_t vtable) {
  static std::mutex lock;
  static std::map<uint32_t, uint32_t> copies;
  std::lock_guard<std::mutex> guard(lock);
  uint32_t& copy = copies[vtable];
  if (copy == 0) {
    const uint32_t block = rex::system::kernel_state()->memory()->SystemHeapAlloc((kVtableWords + 1) * 4);
    if (block == 0) return 0;
    std::memcpy(base + block, base + vtable - 4, (kVtableWords + 1) * 4);  // the word in front: the class's RTTI
    copy = block + 4;
    StoreWord(base, copy + kMaterialSlot, kNoFunction);
  }
  return copy;
}

bool TestTake(uint8_t* base, uint32_t bound) {
  const uint32_t vtable = LoadWord(base, bound);
  if (BoundGone(vtable) || LoadWord(base, vtable + kMaterialSlot) != kPolyhedronMaterial) return false;
  const int64_t ms = NowNs() / 1000000;
  int64_t next = g_test_next_ms.load(std::memory_order_relaxed);
  if (next == 0) {  // from 20 s after the first query on: not in the menus' or a load's first ones
    g_test_next_ms.compare_exchange_strong(next, ms + 20000);
    return false;
  }
  if (ms < next || !g_test_next_ms.compare_exchange_strong(next, ms + (TestMode() == 2 ? 200 : 1000))) return false;
  const uint32_t copy = TestVtable(base, vtable);
  if (copy == 0) return false;
  t_test_bound = bound;
  t_test_vtable = vtable;
  StoreWord(base, bound, copy);
  return true;
}

// A call of no function: is it the material call (slot 19: the shape in r3, a byte in r4) on the shape this thread's query
// tests? Then the call gives material 0. What the shape's vtable is by now does not matter: the one the call used was no
// shape's, and another thread may have changed it since (runs bg1 and bg2: two workers in the same shape).
bool BadCall(PPCContext& ctx, uint8_t* base, uint32_t target) {
  const uint32_t bound = g_query_bound;
  if (bound != 0 && ctx.r3.u32 == bound && ctx.r4.u32 < 256) {
    NoteGone(bound, LoadWord(base, bound), true);
    if (DeadBoundSkip()) {
      if (t_test_bound == bound) TestPutBack(base);
      ctx.r3.u64 = 0;
      return true;
    }
  }
  uint32_t vtable = 0;
#if REX_PLATFORM_SWITCH
  if (bound != 0 && RexCrashReadable(base + bound, 4)) vtable = LoadWord(base, bound);  // its memory may be given back
#endif
  const std::string line = fmt::format("[mpayne3_physics] a call of no function ({:08X}); the thread's newest collision query tested "
                                       "shape {:08X} (vtable {:08X})", target, bound, vtable);
  REXLOG_ERROR("{}", line);
#if REX_PLATFORM_SWITCH
  RexCrashNote(line.c_str());
#endif
  return false;
}
[[maybe_unused]] const bool g_bad_call_set = (rex::runtime::SetBadCallHandler(&BadCall), true);
}  // namespace

bool GoneBoundQuery(uint8_t* base, uint32_t bound) {
  bool made = false;
  if (g_bound_test) [[unlikely]] {
    TestPutBack(base);
    made = TestTake(base, bound);
    if (made && TestMode() == 2) return false;  // it goes on as a live one: gone in the middle of the test
  }
  const uint32_t vtable = LoadWord(base, bound);
  if (!BoundGone(vtable)) return false;
  NoteGone(bound, vtable, false);
  if (made) TestPutBack(base);
  return DeadBoundSkip();
}
}  // namespace mpayne3::physics

// The two query functions without a bulk copy.
REX_EXTERN(__imp__sub_82F04A10);
REX_HOOK_RAW(sub_82F04A10) {
  if (mpayne3::physics::SkipBoundQuery(ctx, base)) return;
  __imp__sub_82F04A10(ctx, base);
}
REX_EXTERN(__imp__sub_82F057C8);
REX_HOOK_RAW(sub_82F057C8) {
  if (mpayne3::physics::SkipBoundQuery(ctx, base)) return;
  __imp__sub_82F057C8(ctx, base);
}

namespace mpayne3::physics {
// Inside rage::phSimulator's update: marks the thread (the outermost entry only) and logs each new thread once.
uint32_t SimEnter() {
  static const bool test = g_bound_test = REXCVAR_GET(mpayne3_physics_dead_bound_test) != 0;  // 2026-12-29
  (void)test;
  auto* t = rex::system::XThread::GetCurrentThread();
  const uint32_t id = (t ? t->thread_id() : 0) + 1;
  uint32_t none = 0;
  const bool outer = g_sim_thread.compare_exchange_strong(none, id, std::memory_order_acq_rel);
  uint32_t noted = g_sim_thread_noted.load(std::memory_order_relaxed);
  if (noted != id && g_sim_thread_noted.compare_exchange_strong(noted, id))
    REXLOG_INFO("[mpayne3_physics] the physics simulator's update (sub_82F0AED8, rage::phSimulator slot 4) runs on "
                "guest thread {}{}",
                t ? ThreadText(t->thread_id(), t->creation_params()->start_address, t->main_thread()) : "?",
                noted == 0 ? "" : fmt::format(" (before: {:08X})", noted - 1));
  if (!outer && none != id) {
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
      REXLOG_WARN("[mpayne3_physics] two threads inside the physics simulator's update at once: {:08X} and {:08X}",
                  none - 1, id - 1);
  }
  return outer ? id : 0;
}
void SimLeave(uint32_t entered) {
  if (entered) g_sim_thread.store(0, std::memory_order_release);
}
}  // namespace mpayne3::physics

// rage::phSimulator's update (vtable 0x82100FC4 slot 4; called only through the vtable, so the hook sees every call).
REX_EXTERN(__imp__sub_82F0AED8);
REX_HOOK_RAW(sub_82F0AED8) {
  const uint32_t entered = mpayne3::physics::SimEnter();
  __imp__sub_82F0AED8(ctx, base);
  mpayne3::physics::SimLeave(entered);
}

// rage::phArticulatedCollider's deleting destructor (vtable 0x8210242C slot 0): r3 the collider.
REX_EXTERN(__imp__sub_82F43990);
REX_HOOK_RAW(sub_82F43990) {
  mpayne3::physics::NoteDestruction(ctx.r3.u32);
  __imp__sub_82F43990(ctx, base);
}
