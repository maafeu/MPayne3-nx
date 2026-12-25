// MPayne3-nx (2026-12-16): the occlusion test's walk over the depth grid stops when its answer is known (exact).
//
// THE GAME
//   The occlusion job rasterises the level's occluders into a grid of 128 x 72 depths (sub_82BB4848; 1/w, nothing
//   there is 0) and tests each object's rectangle against it: sub_822BD0C0 goes over every cell of the rectangle, sixteen
//   depths a round, and ORs "the object is nearer than this cell, and the cell is in the rectangle" into four vectors.
//   Two callers:
//     sub_82952D80 (the scene's objects): visible when ANY lane of the OR is set, or when the object's depth is
//       negative (it reaches behind the camera), and the rectangle has a height;
//     sub_822BD588 (single questions of the main thread): the same with EVERY lane.
//   The walk never looks at what it has. Counted on the PC over 262,144 walks each (the nightclub / s_nyc2):
//     the depth is negative, the rectangle is nearly the whole grid, and the answer is
//     known before the walk                                                               73.5 % / 68.6 % of the rounds
//     a lane is set, nearly always in the first round, and the walk goes on               26.5 % / 30.0 % (needed: 0.7 / 1.2 %)
//     the object is hidden: every round is needed                                             0 % /  1.4 %
//
// THE CHANGE (tools/mp3_patch_depth_walk.py writes it into the machine copies that hold the walk)
//   - a negative depth: no walk. Both callers OR the lanes with "0 > depth", which is all ones then;
//   - sub_82952D80's walk ends after the round that sets a lane: it asks only whether one is set, and a lane once set
//     stays set.
//   No branch and no line is added: the walk's own loop counters are brought to their end, so the functions keep their
//   trained profile (gcc drops a function's profile when its control flow changes).
//   Not reproduced: what the walk leaves in volatile registers besides the answer, which neither caller reads.
#include <rex/cvar.h>

#include <cstdint>

namespace mpayne3::depth_walk {
// 1 or 0. A plain variable, read once a walk: a call there would change the functions' control flow for gcc's profile.
uint32_t g_on = 1;
}  // namespace mpayne3::depth_walk

// REXCVAR_DEFINE_BOOL, whose setter also sets the variable above.
bool& FLAGS_mpayne3_depth_walk_storage_() {
  static bool storage = true;
  return storage;
}
static auto _cvar_reg_mpayne3_depth_walk =
    ::rex::cvar::FlagRegistrar(
        {"mpayne3_depth_walk", ::rex::cvar::FlagType::Boolean, "MPayne3",
         "The occlusion test's walk over the depth grid stops when its answer is known (exact: "
         "app/src/mpayne3_depth_walk.cpp). Off: it goes over the whole rectangle, as the game does",
         [](std::string_view v) {
           const bool value = ::rex::string::from_string<bool>(v, false);
           FLAGS_mpayne3_depth_walk_storage_() = value;
           ::mpayne3::depth_walk::g_on = value ? 1u : 0u;
           return true;
         },
         []() { return FLAGS_mpayne3_depth_walk_storage_() ? "true" : "false"; }, [](std::string_view) {},
         ::rex::cvar::Lifecycle::kHotReload, {}, "true", false})
        .lifecycle(rex::cvar::Lifecycle::kInitOnly);
