// MPayne3-nx (2026-12-14, the user: "Yes, start that": docked's slower stretches): a census of the visibility items the
// main thread runs. PC only, a diagnostic (key mpayne3_vis_census, off).
//
// The PC's main-thread call tree (the scratchpad's pc_main_tree.py over the fights): sub_824627B0 (32 % of the main
// thread's running samples) drains a queue with sub_82461D50: under a lock it takes one item, calls the item's function
// (item+0) with r3 = item+4, and moves the item to a done ring. In the fights the function is sub_82953408 (20 % of the
// samples): it unpacks the payload and runs sub_82953018, the per-entity frustum and occlusion loop (sub_82952F10, the
// hierarchical-depth rectangle test). This hook times each call and records its payload (the entity list +24, its byte
// size +28 (32-byte entries), the value +32 it stores into the context at +14260, the bytes +72 / +73, the output +48),
// (reached through cpu/hot/mp3_vis_census.h: the item function has a bulk copy, whose hook asks TryCustomOverride first)
// groups the calls into passes (a gap of 3 ms or more starts a new one) and logs a summary every 10 s: passes a second,
// items and entities a pass, the time, and how many items in a pass had a list (address and size) another item of the
// same pass had too: work done twice.
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <fmt/format.h>

#if !REX_PLATFORM_SWITCH

REXCVAR_DEFINE_BOOL(mpayne3_vis_census, false, "MPayne3",
                    "PC diagnostic: time and count the main thread's visibility items (sub_82953408, run from the queue "
                    "sub_824627B0 drains) and log a summary every 10 s: passes, items and entities a pass, lists tested "
                    "twice in one pass")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::vis {
namespace {

uint32_t Load32(const uint8_t* base, uint32_t va) {
  const uint8_t* p = base + va;
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

struct Item {
  uint32_t list, bytes, view, out;
  uint8_t b72, b73;
  int64_t ns;
  uint32_t words[20];  // the payload +0 .. +79, for the one-time dump of a pass's repeated lists
  size_t thread;
};

struct State {
  std::mutex mutex;
  std::vector<Item> pass;
  int64_t pass_end = 0;
  int64_t window_start = 0;
  // the window's sums
  uint64_t passes = 0, items = 0, entities = 0, ns = 0, dup_items = 0, dup_entities = 0, dup_ns = 0;
  uint64_t max_items = 0;
  int64_t first_ns = 0;
  bool dumped = false;
  std::map<uint32_t, std::pair<uint64_t, uint64_t>> by_view;  // view -> (items, entities)
  std::map<std::pair<uint8_t, uint8_t>, uint64_t> by_kind;     // (+72, +73) -> items
};
State& S() {
  static State s;
  return s;
}

void DumpRepeats(State& s) {
  std::map<std::pair<uint32_t, uint32_t>, int> count;
  for (const Item& it : s.pass) ++count[{it.list, it.bytes}];
  int k = 0;
  for (const Item& it : s.pass) {
    ++k;
    if (count[{it.list, it.bytes}] < 2) continue;
    std::string w;
    for (int i = 0; i < 20; ++i) w += fmt::format(" {:08X}", it.words[i]);
    REXLOG_INFO("[mpayne3_vis] repeat: item {} of {}, thread {:016X}, list {:08X} ({} entities), {:.3f} ms; payload:{}",
                k, s.pass.size(), uint64_t(it.thread), it.list, it.bytes >> 5, double(it.ns) / 1e6, w);
  }
}

void ClosePass(State& s) {
  if (s.pass.empty()) return;
  if (!s.dumped && s.pass_end - s.first_ns > 120000000000LL) {
    s.dumped = true;
    DumpRepeats(s);
  }
  ++s.passes;
  s.max_items = std::max<uint64_t>(s.max_items, s.pass.size());
  std::set<std::pair<uint32_t, uint32_t>> seen;
  for (const Item& it : s.pass) {
    const uint64_t n = it.bytes >> 5;
    ++s.items;
    s.entities += n;
    s.ns += uint64_t(it.ns);
    auto& v = s.by_view[it.view];
    ++v.first;
    v.second += n;
    ++s.by_kind[{it.b72, it.b73}];
    if (!seen.insert({it.list, it.bytes}).second) {
      ++s.dup_items;
      s.dup_entities += n;
      s.dup_ns += uint64_t(it.ns);
    }
  }
  s.pass.clear();
}

void Report(State& s, int64_t now) {
  const double secs = double(now - s.window_start) / 1e9;
  std::string views, kinds;
  for (const auto& [view, ie] : s.by_view)
    views += fmt::format(" {:08X}: {} items {} entities;", view, ie.first, ie.second);
  for (const auto& [k, n] : s.by_kind) kinds += fmt::format(" ({},{}) {};", k.first, k.second, n);
  REXLOG_INFO("[mpayne3_vis] {:.1f} s: {} passes ({:.1f} a second), {:.1f} items and {:.0f} entities a pass (at most "
              "{} items), {:.3f} ms a pass in the items; {} items ({} entities, {:.3f} ms a pass) had a list another "
              "item of the same pass had; by +32:{} by (+72,+73):{}",
              secs, s.passes, double(s.passes) / secs, s.passes ? double(s.items) / double(s.passes) : 0.0,
              s.passes ? double(s.entities) / double(s.passes) : 0.0, s.max_items,
              s.passes ? double(s.ns) / 1e6 / double(s.passes) : 0.0, s.dup_items, s.dup_entities,
              s.passes ? double(s.dup_ns) / 1e6 / double(s.passes) : 0.0, views, kinds);
  s.passes = s.items = s.entities = s.ns = s.dup_items = s.dup_entities = s.dup_ns = s.max_items = 0;
  s.by_view.clear();
  s.by_kind.clear();
  s.window_start = now;
}

}  // namespace
}  // namespace mpayne3::vis

namespace mpayne3::vis {
bool CensusOn() {
  static const bool on = REXCVAR_GET(mpayne3_vis_census);
  return on;
}

void Run(PPCContext& ctx, uint8_t* base, void (*fn)(PPCContext&, uint8_t*)) {
  const uint32_t p = ctx.r3.u32;
  Item it{Load32(base, p + 24), Load32(base, p + 28), Load32(base, p + 32), Load32(base, p + 48), base[p + 72],
          base[p + 73], 0, {}, std::hash<std::thread::id>{}(std::this_thread::get_id())};
  for (int i = 0; i < 20; ++i) it.words[i] = Load32(base, p + 4 * i);
  const int64_t t0 = NowNs();
  fn(ctx, base);
  const int64_t t1 = NowNs();
  it.ns = t1 - t0;
  State& s = S();
  std::lock_guard lock(s.mutex);
  if (s.window_start == 0) s.window_start = s.first_ns = t0;
  if (!s.pass.empty() && t0 - s.pass_end >= 3000000) ClosePass(s);
  s.pass.push_back(it);
  s.pass_end = t1;
  if (t1 - s.window_start >= 10000000000LL) {
    ClosePass(s);
    Report(s, t1);
  }
}
}  // namespace mpayne3::vis

#endif  // !REX_PLATFORM_SWITCH
