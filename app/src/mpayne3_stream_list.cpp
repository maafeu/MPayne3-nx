// MPayne3-nx (2026-12-16): a lock on the streaming module's hash maps (run pose2's crash on the PC).
//
// The streaming module (the object at 831D5554) keeps its loaded and requested files in hash maps that share one pool
// of 5,000 entries (831D550C: the count at 4, the size at 8, the first free entry at 12). sub_821F89A8 puts a file in a
// map (it takes the pool's first free entry through sub_821F8918), sub_821F7C00 takes one out (the entry goes back to
// the pool). The main thread and the loader (sub_824BD040) both call them, and the game has no lock there: two threads
// that take the same free entry leave the pool's first free entry a link with a file number over its first half
// (38354F28 in run pose2), and the next file added reads from there. On the console it has never been seen; the window
// is a few instructions.
//
// 2026-12-19 (the office restart, docs/ultimate-sync.md section 11): sub_821F7CB0 takes a file out too, from the maps
// sub_821F89A8 fills (their entries linked at +20; sub_821F7C00's at +4), during play, from the game's code
// (sub_821F7E68, sub_821F8DD8, ...); it had no Guard, and a pool whose entry it gave back while the loader took one
// leaves a bad count or free list: the loader's next file then asks for the game's restart (sub_82C62E50, the pool
// "full"). It has the Guard now, and the teardown's two map clears (sub_821F79D8, sub_821F7A90) as well.
//
// tools/mp3_patch_stream_list.py puts a Guard at the start of each. With one thread at a time nothing changes: the same
// instructions on the same memory. A recursive mutex: a map's first use allocates its table, and an allocation may
// free files.
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>

REXCVAR_DEFINE_BOOL(mpayne3_stream_list_lock, true, "MPayne3",
                    "One thread at a time in the streaming module's file maps (tools/mp3_patch_stream_list.py): the "
                    "game has no lock there, and two threads that take the same free entry crash it later (run "
                    "pose2, the boat's load on the PC). Off: as the game does")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::stream_list {
struct Guard {
  Guard();
  ~Guard();
  bool held;
};

namespace {
std::recursive_mutex g_lock;
uint64_t g_calls = 0;  // both under the lock
uint64_t g_met = 0;    // another thread was inside
int64_t g_logged_ms = 0;
// 2026-12-18 (the office restart, docs/ultimate-sync.md section 11): the pool's use. sub_821F8C38 asks for the game's
// restart (sub_82C62E50) when the pool's count (831D54A8 + 104) has reached 5,000. Read under the lock, after each change.
constexpr uint32_t kModule = 0x831D54A8u, kPoolCount = kModule + 104, kMapLoaded = kModule + 80, kMapAsked = kModule + 120;
uint32_t g_pool_most = 0, g_pool_mark = 1000;
const uint8_t* g_base = nullptr;

uint32_t Be32(uint32_t va) {
  uint32_t v;
  std::memcpy(&v, g_base + va, 4);
  return __builtin_bswap32(v);
}
uint32_t Be16(uint32_t va) {
  uint16_t v;
  std::memcpy(&v, g_base + va, 2);
  return __builtin_bswap16(v);
}

bool On() {
  static const bool on = REXCVAR_GET(mpayne3_stream_list_lock);
  return on;
}
}  // namespace

Guard::Guard() : held(On()) {
  if (!held) return;
  const bool met = !g_lock.try_lock();
  if (met) g_lock.lock();
  ++g_calls;
  if (met) ++g_met;
  if (met || (g_calls & 1023) == 0) {
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - g_logged_ms > 60000 || (met && g_met <= 8)) {
      g_logged_ms = now;
      REXLOG_INFO("[mpayne3_stream_list_lock] {} changes of the file maps, {} of them met another thread inside",
                  g_calls, g_met);
    }
  }
}

Guard::~Guard() {
  if (!held) return;
  if (!g_base) g_base = rex::Runtime::instance()->memory()->TranslateVirtual<uint8_t*>(0);
  const uint32_t used = Be32(kPoolCount);
  if (used > g_pool_most) g_pool_most = used;
  if (used >= g_pool_mark || (g_calls & 1023) == 0) {
    if (used >= g_pool_mark) g_pool_mark = (used / 250 + 1) * 250;
    REXLOG_INFO("[mpayne3_stream_list_lock] pool: {} of 5000 entries in use (the most so far {}); map +80 holds {}, map +120 "
                "holds {}; {} changes",
                used, g_pool_most, Be16(kMapLoaded + 6), Be16(kMapAsked + 6), g_calls);
  }
  g_lock.unlock();
}
}  // namespace mpayne3::stream_list
