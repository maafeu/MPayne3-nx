// MPayne3-nx (2026-12-11): how far the shadow cascades reach, as a key (docs/MPayne3-notes.md, "The shadow cascades'
// reach").
//
// THE GAME
//   RAGE's cascade shadows (CRenderPhaseCascadeShadows) draw up to three cascades into one 800x800 depth target, in
//   the docked fights 44-54 % of a frame's draws (run CK_ab's GPU profile). The cascade count is the int at 0x830F6A40
//   (3: the image's .data value; sub_824D9838 sets it). The distances are a table of three rows of four floats at
//   0x83437D50, a row per count: row k - 1 holds [near, the k - 1 splits, far] for k cascades (what follows is not
//   read). sub_824D9AB0 fills it when a level loads, from the level's common:/data/levels/<level>/cascade_shadows.dat
//   ("%f %f %f %f", three lines), or from the defaults at 0x8202C0D8 when the level has none: (0.1 20 30 40),
//   (0.1 9 30 40), (0.1 4.5 15 60). Every frame the cascade setup sub_824DA938 calls sub_824D8BD0, which copies row
//   count - 1 to 0x83437D80 (scaled by the two range factors at 0x830F6A44 / 0x830F6A48 when they are not 1), and
//   takes its element 0 as the shadow frustum's near and its element [count] as its far. The eight levels that have
//   the file end their third cascade at 30 or 35 m; the others (the fights' s_fashion among them) at 60 m.
//
// THE KEY
//   mpayne3_shadow_far_m = 0 (the default): nothing is read or written. X > 0: once a frame (the frame limiter's hook,
//   mpayne3_frame_lock.cpp) each row's far end is held to at most X m, and never closer than 1 m past the row's last
//   split, so no cascade becomes empty. The splits stay where the game has them. The game's own values are kept: they
//   are written back in the in-run A/B's off half (target 995), and a level load's new table is taken as the game's
//   (a stored far end has its lowest bit flipped, so a word that differs from it is the game's, even the same metres).
//   It changes the picture (no cascade shadows past X m), so it is a picture option, off by default; the user decides.
//   The writes are single aligned floats; sub_824D8BD0 reads each once a frame, so a frame sees the old or the new.
#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_DOUBLE(mpayne3_shadow_far_m, 0.0, "MPayne3",
                      "The shadow cascades' far end held to at most this many metres (the game's: 60 in levels "
                      "without their own cascade_shadows.dat, 30-35 in the others). Fewer shadow draws, no cascade "
                      "shadows past it: a picture option. 0 = the game's own (the default). In-run A/B 995 turns it "
                      "off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// 2026-12-14 (the user: "get the picture options of the heavy chapters"): app/src/cpu/hot/mp3_shadow_cascades.h.
REXCVAR_DEFINE_INT32(mpayne3_shadow_cascades_max, 0, "MPayne3",
                     "At most this many shadow cascades (the game's: 2 in play, 3 on the menus). 1: one cascade to "
                     "the table's first far end (20 m in most levels), each shadow caster drawn once: fewer draws, no "
                     "cascade shadows past it and less shadow detail near the camera: a picture option. 0 = the "
                     "game's own (the default). In-run A/B 996 turns it off in the off half")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::shadows {

uint32_t CascadeCap() {
  static const uint32_t cap = uint32_t(REXCVAR_GET(mpayne3_shadow_cascades_max));
  if (cap == 0 || cap >= 3) [[likely]]
    return 0;
  return banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) == 996 ? 0 : cap;
}

void CascadeNote(uint32_t game, uint32_t capped) {
  // The game's thread that runs sub_823D7B88 (once a frame): a line when the pair changes, the first 40.
  static uint32_t last_game = 0xFFFFFFFFu, last_capped = 0xFFFFFFFFu;
  static int lines = 0;
  if (game == last_game && capped == last_capped)
    return;
  last_game = game;
  last_capped = capped;
  if (lines++ < 40)
    REXLOG_INFO("[mpayne3_shadow_cascades] the game's cascade count {}, {} drawn (mpayne3_shadow_cascades_max {})",
                game, capped, REXCVAR_GET(mpayne3_shadow_cascades_max));
}

namespace {
constexpr uint32_t kCountVa = 0x830F6A40;  // the cascade count (1-3)
constexpr uint32_t kTableVa = 0x83437D50;  // three rows of four floats
constexpr int kRows = 3;
constexpr int kAbTarget = 995;

uint32_t LoadBits(const uint8_t* base, uint32_t va) {
  return __builtin_bswap32(*reinterpret_cast<const volatile uint32_t*>(base + va));
}

void StoreBits(uint8_t* base, uint32_t va, uint32_t bits) {
  *reinterpret_cast<volatile uint32_t*>(base + va) = __builtin_bswap32(bits);
}

// The frame limiter's thread only (one call a frame).
struct State {
  bool have = false;
  uint32_t game[kRows * 4] = {};     // the game's own values, as the bits it wrote
  uint32_t written[kRows] = {};      // what this file last stored at each row's far end
  bool wrote[kRows] = {};
  uint32_t logged[kRows * 4] = {};   // the game's values last logged
  uint32_t logged_count = 0;
  bool logged_any = false;
  bool warned = false;
};
State g;

bool RowValid(const uint32_t* row, int k) {  // [near, k - 1 splits, far]: near in (0, 10), rising, far up to 10 km
  const float near_m = std::bit_cast<float>(row[0]);
  if (!(near_m > 0.0f && near_m < 10.0f))
    return false;
  float prev = near_m;
  for (int i = 1; i <= k; ++i) {
    const float v = std::bit_cast<float>(row[i]);
    if (!(v >= prev && v <= 10000.0f))
      return false;
    prev = v;
  }
  return true;
}
}  // namespace

void OnFrame(uint8_t* base) {
  static const double far_m = REXCVAR_GET(mpayne3_shadow_far_m);
  if (!(far_m > 0.0))
    return;
  uint32_t now[kRows * 4];
  for (int i = 0; i < kRows * 4; ++i)
    now[i] = LoadBits(base, kTableVa + 4u * uint32_t(i));
  // The game's values: each word not as this file last stored it is the game's (the first frame, a level load).
  for (int i = 0; i < kRows * 4; ++i) {
    const int r = i / 4;
    const bool ours = g.have && (i % 4) == r + 1 && g.wrote[r] && now[i] == g.written[r];
    if (!ours)
      g.game[i] = now[i];
  }
  g.have = true;
  bool all_zero = true;
  for (int i = 0; i < kRows * 4; ++i)
    all_zero = all_zero && g.game[i] == 0;
  if (all_zero)
    return;  // before the first level's table
  bool valid = true;
  for (int r = 0; r < kRows; ++r)
    valid = valid && RowValid(&g.game[r * 4], r + 1);
  const uint32_t count = LoadBits(base, kCountVa);
  if (!valid || count < 1 || count > 3) {
    if (!g.warned) {
      g.warned = true;
      REXLOG_WARN("[mpayne3_shadow_far] the words at {:08X} / {:08X} are not a cascade table (count {}): key "
                  "ignored", kTableVa, kCountVa, count);
    }
    return;
  }
  const bool on = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != kAbTarget;
  for (int r = 0; r < kRows; ++r) {
    const int i = r * 4 + r + 1;  // the row's far end
    uint32_t target = g.game[i];
    if (on) {
      const float game_far = std::bit_cast<float>(g.game[i]);
      const float last_split = std::bit_cast<float>(g.game[i - 1]);
      float capped = game_far < float(far_m) ? game_far : float(far_m);
      if (capped < last_split + 1.0f)
        capped = last_split + 1.0f < game_far ? last_split + 1.0f : game_far;
      // Stored with its lowest bit flipped (one unit in the last place, a few micrometres), so a level load that
      // writes the same distance (a file's 30.000000) is still seen as the game's.
      if (std::bit_cast<uint32_t>(capped) != g.game[i])
        target = std::bit_cast<uint32_t>(capped) ^ 1u;
    }
    if (now[i] != target)
      StoreBits(base, kTableVa + 4u * uint32_t(i), target);
    g.written[r] = target;
    g.wrote[r] = true;
  }
  if (!g.logged_any || count != g.logged_count || std::memcmp(g.logged, g.game, sizeof g.game) != 0) {
    g.logged_any = true;
    g.logged_count = count;
    std::memcpy(g.logged, g.game, sizeof g.game);
    const auto f = [](uint32_t bits) { return double(std::bit_cast<float>(bits)); };
    REXLOG_INFO("[mpayne3_shadow_far] the game's cascades: count {}; rows ({:.2f} {:.2f}) ({:.2f} {:.2f} {:.2f}) "
                "({:.2f} {:.2f} {:.2f} {:.2f}); each far end held to {:.2f} m (A/B 995: off in its off half)",
                count, f(g.game[0]), f(g.game[1]), f(g.game[4]), f(g.game[5]), f(g.game[6]), f(g.game[8]),
                f(g.game[9]), f(g.game[10]), f(g.game[11]), far_m);
  }
}
}  // namespace mpayne3::shadows
