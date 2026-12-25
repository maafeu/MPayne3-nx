// MPayne3-nx (2026-12-14): values for the game's own RAGE switches (rage::sysParam), for test runs only. Key
// mpayne3_game_switches, empty by default: with it empty this file changes nothing.
//
// The game declares 406 switches (level, cp, disableattract, nomovies, playerinvincible ...): each a 20-byte object
// (+0 the name, +4 the value string, +12 the next) built by sub_82C63930 in the static initializers. This release build
// no longer parses a command line into them (the SDK's `cl` key reaches the kernel's ExLoadedCommandLine, but nothing
// reads it into a switch: the only setter is the script tunables' PARAM context, booleans only). The game still reads
// them: `level` and `cp` (sub_82225C40) seed the current level and checkpoint words (0x830DD7C0, 0x8322D930), and the
// start-up check at sub_8223B808 skips the attract screens when magdemo, disableattract or level is set.
//
// The key takes "name=value" or "name" (meaning "true"), comma-separated, e.g. "level=5,cp=0,disableattract". On the
// first call of sub_8223B7B0 (cpu/hot/mp3_game_switches.h; the constructor sub_82C63930 itself cannot be hooked: its
// 402 calls go to inline copies, tools/inline_leaves.py) the game's switch list is walked and each listed switch gets
// a copy of its value in the guest's system heap at its +4, as the command line once did; level and cp also go into
// the two words sub_82225C38 had already read them into. No picture change; it only chooses where a test run starts.
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>

REXCVAR_DEFINE_STRING(mpayne3_game_switches, "", "MPayne3",
                      "Test runs only: values for the game's own RAGE switches, which this release build no longer reads "
                      "from a command line. \"name=value\" or \"name\" (true), comma-separated, e.g. "
                      "\"level=5,cp=0,disableattract\". Empty = none (the game as shipped)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_INT32(mpayne3_start_level, 0, "MPayne3",
                     "Test runs only: when the game's level list is first filled (before the menus), swap level 1 "
                     "(s_fashion, where a new game starts) with this level of the list (the log's \"[mpayne3_switches] "
                     "level N\" lines; 2-20 are the story's levels), so a new game starts there. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// MPayne3-nx (2026-12-16): the same, the way the game itself changes level (tools/mp3_patch_start_chapter.py).
REXCVAR_DEFINE_INT32(mpayne3_start_chapter, 0, "MPayne3",
                     "Test runs only: the menus' first request for a new game becomes a request for this level "
                     "(2-20: the story's chapters), so the game's own level number is right, unlike with "
                     "mpayne3_start_level. 0 = off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_INT32(mpayne3_start_checkpoint, 0, "MPayne3",
                     "Test runs only: with mpayne3_start_chapter, the checkpoint of that chapter to start from (0: its "
                     "beginning)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// MPayne3-nx (2026-12-16): a tour through the story's checkpoints in one run: every section's shader variants, pictures,
// crashes and frame rates.
REXCVAR_DEFINE_STRING(mpayne3_walk, "", "MPayne3",
                      "Test runs only: the places to visit one after the other, \"chapter:checkpoint\" or "
                      "\"chapter:first-last\", comma-separated (\"3:0-9,18:4\"); the first one instead of the new game. "
                      "Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mpayne3_walk_s, 60, "MPayne3", "Test runs only: seconds from one place of mpayne3_walk to the next")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::switches {
namespace {

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}

std::string Trim(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t");
  if (a == std::string::npos) return {};
  const size_t b = s.find_last_not_of(" \t");
  return s.substr(a, b - a + 1);
}

const std::map<std::string, std::string>& Wanted() {
  static const std::map<std::string, std::string> wanted = [] {
    std::map<std::string, std::string> m;
    const std::string text = REXCVAR_GET(mpayne3_game_switches);
    size_t at = 0;
    while (at <= text.size()) {
      size_t end = text.find(',', at);
      if (end == std::string::npos) end = text.size();
      const std::string item = Trim(text.substr(at, end - at));
      if (!item.empty()) {
        const size_t eq = item.find('=');
        if (eq == std::string::npos)
          m[Lower(item)] = "true";
        else
          m[Lower(Trim(item.substr(0, eq)))] = Trim(item.substr(eq + 1));
      }
      at = end + 1;
    }
    return m;
  }();
  return wanted;
}

}  // namespace
}  // namespace mpayne3::switches

namespace mpayne3::switches {

bool Any() {
  static const bool any = !Wanted().empty() || REXCVAR_GET(mpayne3_start_level) > 0;
  return any;
}

// The game's switch list: the head at kListHead, each object +0 the name, +4 the value string, +12 the next
// (sub_82C63930, the constructor; sub_82C64050, the lookup).
constexpr uint32_t kListHead = 0x836CBAD4;
// sub_82225C38 reads `level` and `cp` into these two words before sub_8223B7B0 runs (the current level and
// checkpoint; default 1 and 0), so they are written here too.
constexpr uint32_t kLevelWord = 0x830DD7C0;
constexpr uint32_t kCheckpointWord = 0x8322D930;
constexpr uint32_t kLevelList = 0x8322D748;

uint32_t Load32(const uint8_t* base, uint32_t va) {
  uint32_t v;
  std::memcpy(&v, base + va, 4);
  return __builtin_bswap32(v);
}

// The game's level list (common:/data/levels.xml; sub_82297B80 looks a name up in it): +0 the entries (96 bytes
// each, the name at +60, the level type at +92), +4 the count (16 bits); a level's index is its place + 1. Logged
// once, with every string field of each entry, at the first call that finds it filled, so a test run can name its
// level.
void LogLevelList(const uint8_t* base) {
  static std::atomic<bool> logged{false};
  if (logged.load(std::memory_order_relaxed)) return;
  const uint32_t entries = Load32(base, kLevelList);
  const uint32_t count = Load32(base, kLevelList + 4) >> 16;
  if (entries == 0 || count == 0 || logged.exchange(true)) return;
  REXLOG_INFO("[mpayne3_switches] the level list: {} levels", count);
  for (uint32_t i = 0; i < count && i < 256; ++i) {
    const uint32_t e = entries + i * 96;
    std::string fields;
    for (uint32_t off = 0; off < 96; off += 4) {
      const uint32_t va = Load32(base, e + off);
      if (va < 0x40000000 || va >= 0xE0000000) continue;
      std::string text;
      for (uint32_t k = 0; k < 64; ++k) {
        const uint8_t c = base[va + k];
        if (c == 0) break;
        if (c < 0x20 || c > 0x7E) {
          text.clear();
          break;
        }
        text += char(c);
      }
      if (text.size() >= 2) fields += fmt::format(" +{}=\"{}\"", off, text);
    }
    REXLOG_INFO("[mpayne3_switches] level {}: type {}{}", i + 1, int32_t(Load32(base, e + 92)), fields);
  }
  const int32_t start = REXCVAR_GET(mpayne3_start_level);
  if (start > 1 && uint32_t(start) <= count) {
    uint8_t* a = const_cast<uint8_t*>(base) + entries;
    uint8_t* b = const_cast<uint8_t*>(base) + entries + uint32_t(start - 1) * 96;
    uint8_t tmp[96];
    std::memcpy(tmp, a, 96);
    std::memcpy(a, b, 96);
    std::memcpy(b, tmp, 96);
    REXLOG_INFO("[mpayne3_switches] levels 1 and {} swapped in the list (mpayne3_start_level): a new game starts at "
                "level {}'s entry", start, start);
  }
}

// mpayne3_walk. The game's own request for a level (sub_82227300(kind, level)) is three words, which its main loop
// (sub_821EA420) answers at the point where it changes levels: the kind (0, the story), the level, then the flag.
constexpr uint32_t kRequestFlag = 0x8322D92C, kRequestKind = 0x830DD7B0, kRequestLevel = 0x830DD7B4;

struct Stop {
  int32_t level, checkpoint;
};

const std::vector<Stop>& Walk() {
  static const std::vector<Stop> stops = [] {
    std::vector<Stop> v;
    const std::string text = REXCVAR_GET(mpayne3_walk);
    size_t at = 0;
    while (at < text.size()) {
      size_t end = text.find(',', at);
      if (end == std::string::npos) end = text.size();
      int level = 0, first = 0, last = -1;
      const int n = std::sscanf(text.substr(at, end - at).c_str(), " %d:%d-%d", &level, &first, &last);
      if (n >= 1 && level >= 1 && level <= 20)
        for (int c = first; c <= (n == 3 ? last : first) && v.size() < 1000; ++c) v.push_back({level, c});
      at = end + 1;
    }
    return v;
  }();
  return stops;
}

std::atomic<size_t> g_walk_at{0};

// Waits, with a line on the game's clock every 12 s (hour, minute, and the hour and minute it is frozen at, -1: not):
// the colours of a place come from its hour (docs/MPayne3-notes.md), so a picture is judged with the hour it has.
void WalkWait(const uint8_t* base, int seconds) {
  auto word = [base](uint32_t va) {
    uint32_t be;
    std::memcpy(&be, base + va, 4);
    return int32_t(__builtin_bswap32(be));
  };
  for (int s = 0; s < seconds;) {
    const int part = std::min(12, seconds - s);
    std::this_thread::sleep_for(std::chrono::seconds(part));
    s += part;
    std::string words;
    for (uint32_t va = 0x83323E70; va < 0x83323EB0; va += 4) words += fmt::format(" {:08X}", uint32_t(word(va)));
    REXLOG_INFO("[mpayne3_walk] clock {}:{:02} (frozen {}:{:02}), 83323E70:{}", word(0x83323E90), word(0x83323E88),
                word(0x83323E94), word(0x83323E8C), words);
  }
}

void WalkThread(uint8_t* base) {
  const std::vector<Stop>& stops = Walk();
  const int step = std::max(5, REXCVAR_GET(mpayne3_walk_s));
  for (size_t i = 1; i < stops.size(); ++i) {
    WalkWait(base, step);
    g_walk_at.store(i);
    REXLOG_INFO("[mpayne3_walk] asks for stop {} of {}: level {} checkpoint {}", i + 1, stops.size(), stops[i].level,
                stops[i].checkpoint);
    auto store32 = [base](uint32_t va, uint32_t value) {
      const uint32_t be = __builtin_bswap32(value);
      std::memcpy(base + va, &be, 4);
    };
    store32(kRequestKind, 0);
    store32(kRequestLevel, uint32_t(stops[i].level));
    std::atomic_thread_fence(std::memory_order_seq_cst);
    base[kRequestFlag] = 1;
  }
  WalkWait(base, step);
  REXLOG_INFO("[mpayne3_walk] done: {} stops", stops.size());
}

bool WalkChange(PPCContext& ctx, uint8_t* base) {
  if (Walk().empty()) return false;
  static std::atomic<int64_t> last{-1};
  const int32_t level = ctx.r3.s32;
  const size_t at = g_walk_at.load();
  const bool mine = level >= 1 && level <= 20 && last.exchange(int64_t(at)) != int64_t(at);
  REXLOG_INFO("[mpayne3_walk] change of level: {} (r4 {} r5 {} r6 {} checkpoint {}){}", level, ctx.r4.s32, ctx.r5.s32,
              ctx.r6.s32, ctx.r7.s32,
              mine ? fmt::format(" -> stop {} of {}: level {} checkpoint {}", at + 1, Walk().size(), Walk()[at].level,
                                 Walk()[at].checkpoint)
                   : "");
  if (!mine) {
    if (level < 1 || level > 20) last.store(-1);  // the menus' own level: the next story level is this stop's again
    return true;
  }
  ctx.r3.s64 = Walk()[at].level;
  ctx.r4.s64 = ctx.r5.s64 = 0;
  ctx.r6.s64 = 1;
  ctx.r7.s64 = Walk()[at].checkpoint;
  static std::atomic<bool> started{false};
  // kept, never joined or detached: on the Switch std::thread::detach() throws (startup_trace.cpp)
  if (!started.exchange(true)) new std::thread(WalkThread, base);
  return true;
}

// At the start of sub_821E9B10(level, r4, r5, new game, checkpoint), which every change of level goes through
// (tools/mp3_patch_start_chapter.py): the first change to a level of the story (1 to 20: a save's "continue"
// brings its own) goes to mpayne3_start_chapter's level, from its first checkpoint.
void ChangeLevel(PPCContext& ctx) {
  if (WalkChange(ctx, rex::Runtime::instance()->memory()->TranslateVirtual<uint8_t*>(0))) return;
  static const int32_t chapter = REXCVAR_GET(mpayne3_start_chapter);
  if (chapter <= 1) return;
  static std::atomic<bool> done{false};
  const int32_t level = ctx.r3.s32;
  const bool mine = level >= 1 && level <= 20 && !done.exchange(true);
  REXLOG_INFO("[mpayne3_switches] change of level: {}{} (r4 {} r5 {} r6 {} checkpoint {})", level,
              mine ? fmt::format(" -> {} (mpayne3_start_chapter)", chapter) : "", ctx.r4.s32, ctx.r5.s32, ctx.r6.s32,
              ctx.r7.s32);
  if (mine) {  // as sub_821EA390 starts the story: a new game, from the chapter's first checkpoint
    ctx.r3.s64 = chapter;
    ctx.r4.s64 = ctx.r5.s64 = 0;
    ctx.r6.s64 = 1;
    ctx.r7.s64 = REXCVAR_GET(mpayne3_start_checkpoint);
  }
}

void Apply(uint8_t* base) {
  LogLevelList(base);
  static std::atomic<bool> done{false};
  if (done.exchange(true)) return;
  rex::memory::Memory* memory = rex::Runtime::instance()->memory();
  auto load32 = [base](uint32_t va) {
    uint32_t v;
    std::memcpy(&v, base + va, 4);
    return __builtin_bswap32(v);
  };
  auto store32 = [base](uint32_t va, uint32_t value) {
    const uint32_t be = __builtin_bswap32(value);
    std::memcpy(base + va, &be, 4);
  };
  std::map<std::string, std::string> left = Wanted();
  int walked = 0;
  for (uint32_t obj = load32(kListHead); obj != 0 && walked < 4096; obj = load32(obj + 12), ++walked) {
    const uint32_t name_va = load32(obj);
    if (name_va == 0) continue;
    char name[64] = {};
    for (size_t i = 0; i + 1 < sizeof(name); ++i) {
      name[i] = char(base[name_va + i]);
      if (!name[i]) break;
    }
    const auto it = left.find(Lower(name));
    if (it == left.end()) continue;
    const uint32_t size = uint32_t(it->second.size() + 1);
    const uint32_t value_va = memory->SystemHeapAlloc(size);
    if (!value_va) {
      REXLOG_ERROR("[mpayne3_switches] no guest memory for the switch {}", name);
      continue;
    }
    std::memcpy(memory->TranslateVirtual<uint8_t*>(value_va), it->second.c_str(), size);
    store32(obj + 4, value_va);
    REXLOG_INFO("[mpayne3_switches] the game's switch {} (object {:08X}) = \"{}\" (test runs only: mpayne3_game_switches)",
                name, obj, it->second);
    if (it->first == "level") store32(kLevelWord, uint32_t(std::strtol(it->second.c_str(), nullptr, 0)));
    if (it->first == "cp") store32(kCheckpointWord, uint32_t(std::strtol(it->second.c_str(), nullptr, 0)));
    left.erase(it);
  }
  for (const auto& [name, value] : left)
    REXLOG_WARN("[mpayne3_switches] the game has no switch named {} ({} in the list)", name, walked);
  REXLOG_INFO("[mpayne3_switches] level word {} checkpoint word {}", int32_t(load32(kLevelWord)),
              int32_t(load32(kCheckpointWord)));
}

}  // namespace mpayne3::switches

// MPayne3-nx (2026-12-16): read by name by the SDK's sampler (switch_perf.cpp).
REXCVAR_DEFINE_STRING(switch_profile_only, "", "Banjo/Enhancements",
                      "Switch: with switch_profile_stacks, only the threads whose name holds this text are sampled (a "
                      "diagnostic: a long frame of one thread in 1 ms steps, the hitches from 100 ms). Empty: all")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
