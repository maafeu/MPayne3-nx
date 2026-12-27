// MPayne3-nx (2026-12-26, the user: "Can we also introduce option to skip the cutscenes?"): cutscenes skip themselves.
// Off by default (mpayne3_skip_cutscenes = false): the game's own code alone.
//
// THE GAME (docs/MPayne3-notes.md, "Skipping cutscenes")
//   A cutscene can be skipped with A already, once its script allows it. Until then A shows "STILL LOADING": a movie
//   between two chapters hides the loading of the next one, and some scenes set up what comes after them.
//   Movies: sub_822A6BC8, once a frame. A skips a movie when +98 is set (the script's SET_TRANSITION_MOVIE_SKIPPABLE)
//   and more than 240 frames of it are left: +101 = 1, then the movie is stopped (sub_822A40E0).
//   Scenes drawn by the game: sub_822B4F08, once a frame while a scene plays. A skips it when +14832 is set (the
//   script's CUTSCENE_ENABLE_SKIP; set when a scene does not say). Of 120 scripts with scenes, 22 leave it set, 34 set it
//   later and 64 clear it for good: those scripts do their own work at set times of the scene, so they are left alone.
//
// HERE
//   With the option on, both get A's answer at the first moment the game would take it, so what loads or happens behind a
//   scene is never cut short. A scene that starts out as allowed is left alone for its first second: some scripts forbid
//   the skip just after the start.
//   The movies of five chapters (2, 10, 11, 12 and 14) are never allowed: their scripts lack the call, though the movies
//   have the skip's key frame, 5 s before the end, as every other one. The other chapters' scripts allow the skip once no
//   streaming request is left and the next scene waits for the movie alone; here the same is asked of these five, for 2 s.
//   Chapter 8 (the boat) begins with the boat ride, not with a scene: its script asks how many frames of the movie are left
//   (GET_TRANSITION_MOVIE_FRAMES_REMAINING, sub_826C8FE0) and hands over within the last 90, which a skip still plays. There
//   that question is the sign that it waits for the movie alone. The last chapter's movie (20), the game's end, plays.
#include "renut_pch.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

REXCVAR_DEFINE_BOOL(mpayne3_skip_cutscenes, false, "MPayne3",
                    "Cutscenes skip themselves as soon as the game would let A skip them; those the game never lets the "
                    "player skip still play. Off (the default): only A skips them");
REXCVAR_DEFINE_BOOL(mpayne3_cutscene_log, false, "MPayne3",
                    "Test runs only: the log says when each cutscene starts, when the game allows its skip, and when it ends");

namespace {

using Clock = std::chrono::steady_clock;
double Since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// The movie player's slot (sub_822A6BC8's r3); the others are for the screens in the game's rooms.
constexpr uint32_t kTransitionSlot = 0x832690E0;
constexpr uint32_t kMovieSkippable = 98;  // u8
constexpr uint32_t kMovieStopped = 99;    // u8: paused, or stopped by a skip
constexpr uint32_t kMovieSkipped = 101;   // u8
constexpr uint32_t kMoviePlays = 100;     // s32 of the movie itself (the slot's first word): 1 while it plays
constexpr uint32_t kBinkFrames = 8, kBinkFrame = 12;  // u32 of Bink's own object (the movie's first word)
constexpr int32_t kMovieLastFrames = 240;             // the game skips none this close to the end

// How many frames are left, as sub_82B5C140.
int32_t FramesLeft(uint8_t* base, uint32_t movie) {
  const uint32_t bink = movie ? REX_LOAD_U32(movie) : 0;
  return bink ? int32_t(REX_LOAD_U32(bink + kBinkFrames) - REX_LOAD_U32(bink + kBinkFrame)) : 0;
}

// The cutscene manager (sub_822B4F08's r3).
constexpr uint32_t kScenePlaying = 304;        // u8
constexpr uint32_t kSceneTime = 316;           // f32, seconds
constexpr uint32_t kSceneName = 11736;         // char[]
constexpr uint32_t kSceneSkippable = 14832;    // u8
constexpr uint32_t kManagerPointer = 0x83269DD8;  // the manager's address (sub_822B37F0)
constexpr uint32_t kSceneWaits = 14826;           // u8: the next scene is ready and starts when the movie ends
constexpr uint32_t kSceneSkips = 0x8322D95C;   // u32: how many scenes were skipped, the game's own count
constexpr uint32_t kSkipNow = 4090, kSkipBefore = 4091;  // u8 of the pad: the skip control, this frame and the last
constexpr double kSceneFirstSeconds = 1.0;

constexpr uint32_t kLevel = 0x830DD7C0;              // u32: the chapter, 1 to 20
constexpr uint32_t kStreamingRequests = 0x831D5560;  // u32: GET_NUMBER_OF_STREAMING_REQUESTS
constexpr double kMovieAloneSeconds = 2.0;

// When a script last asked how many frames of the movie are left (the game's thread; the movies are the renderer's).
std::atomic<Clock::rep> frames_asked_at{0};

// A movie its chapter's script never allows to skip, when nothing but the movie is waited for.
bool OnlyTheMovieIsLeft(uint8_t* base) {
  if (REX_LOAD_U32(kStreamingRequests) != 0) return false;
  const uint32_t level = REX_LOAD_U32(kLevel), manager = REX_LOAD_U32(kManagerPointer);
  if (level == 8) return Since(Clock::time_point(Clock::duration(frames_asked_at.load(std::memory_order_relaxed)))) < 0.5;
  return (level == 2 || (level >= 10 && level <= 12) || level == 14) && manager &&
         REX_LOAD_U8(manager + kSceneWaits) != 0;
}

std::string SceneName(uint8_t* base, uint32_t manager) {
  std::string s;
  for (uint32_t i = 0; i < 48; ++i) {
    const uint8_t c = REX_LOAD_U8(manager + kSceneName + i);
    if (c < 0x20 || c > 0x7E) break;
    s += char(c);
  }
  return s;
}

}  // namespace

REX_EXTERN(__imp__sub_822A6BC8);
REX_EXTERN(__imp__sub_822B4F08);
REX_EXTERN(__imp__sub_826C8FE0);
// Not hooked: called by their direct names, which tools/direct_calls.py does not take for hooks.
REX_EXTERN(__imp__sub_822A40E0);
REX_EXTERN(__imp__sub_8223B480);

REX_HOOK_RAW(sub_822A6BC8) {
  const bool on = REXCVAR_GET(mpayne3_skip_cutscenes), log = REXCVAR_GET(mpayne3_cutscene_log);
  const uint32_t slot = ctx.r3.u32;
  if ((on || log) && slot == kTransitionSlot) {
    const uint32_t movie = REX_LOAD_U32(slot);
    bool skippable = REX_LOAD_U8(slot + kMovieSkippable) != 0;
    if (!skippable && movie) {
      static Clock::time_point busy_at = Clock::now();
      if (!OnlyTheMovieIsLeft(base)) busy_at = Clock::now();
      skippable = Since(busy_at) > kMovieAloneSeconds;
    }
    const int32_t left = FramesLeft(base, movie);
    if (log) {
      static uint32_t last_movie = 0;
      static bool last_skippable = false;
      if (movie != last_movie || skippable != last_skippable)
        REXLOG_INFO("[mpayne3_cutscenes] movie {:08X}: {}, {} frames left", movie,
                    skippable ? "can be skipped" : "cannot be skipped", left);
      last_movie = movie;
      last_skippable = skippable;
    }
    static Clock::time_point skipped_at;  // a skip goes to the movie's next key frame: if that is not its end, once more
    if (on && movie && skippable && left > kMovieLastFrames && !REX_LOAD_U8(slot + kMovieStopped) &&
        !REX_LOAD_U8(slot + kMovieSkipped) && REX_LOAD_U32(movie + kMoviePlays) == 1 && Since(skipped_at) > 1.0) {
      skipped_at = Clock::now();
      REXLOG_INFO("[mpayne3_cutscenes] a movie skipped, {:.0f} s before its end", left / 30.0);
      // the game's own two steps for A; the call below then goes on as after them
      REX_STORE_U8(slot + kMovieSkipped, 1);
      __imp__sub_822A40E0(ctx, base);
      ctx.r3.u64 = slot;
    }
  }
  __imp__sub_822A6BC8(ctx, base);
}

REX_HOOK_RAW(sub_826C8FE0) {
  if (REXCVAR_GET(mpayne3_skip_cutscenes))
    frames_asked_at.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
  __imp__sub_826C8FE0(ctx, base);
}

REX_HOOK_RAW(sub_822B4F08) {
  const bool on = REXCVAR_GET(mpayne3_skip_cutscenes), log = REXCVAR_GET(mpayne3_cutscene_log);
  if (!on && !log) return __imp__sub_822B4F08(ctx, base);
  const uint32_t manager = ctx.r3.u32;
  if (!REX_LOAD_U8(manager + kScenePlaying)) return __imp__sub_822B4F08(ctx, base);
  static std::string scene;  // the scene that played last; the game calls this only while one plays
  static float last_at = 0.0f;
  static bool allowed = false, skipped = false;
  static Clock::time_point allowed_at;
  const bool skippable = REX_LOAD_U8(manager + kSceneSkippable) != 0;
  const std::string name = SceneName(base, manager);
  const float at = REX_LOAD_F32(manager + kSceneTime);
  if (name != scene || at < last_at - 0.5f) {  // another scene, or the same one again (a checkpoint played again)
    if (log) REXLOG_INFO("[mpayne3_cutscenes] {}: starts, the skip is {}", name, skippable ? "allowed" : "not allowed");
    scene = name;
    allowed = skipped = false;
  }
  last_at = at;
  if (skippable != allowed) {
    if (log) REXLOG_INFO("[mpayne3_cutscenes] {}: skip {} at {:.1f} s", name, skippable ? "allowed" : "not allowed", at);
    allowed = skippable;
    allowed_at = Clock::now();
  }
  if (!on || !allowed || skipped || Since(allowed_at) < kSceneFirstSeconds) {
    __imp__sub_822B4F08(ctx, base);
    return;
  }
  // The skip control as newly pressed, for the game's own check alone.
  ctx.r3.u64 = 1;
  __imp__sub_8223B480(ctx, base);
  const uint32_t pad = ctx.r3.u32;
  const uint8_t now = REX_LOAD_U8(pad + kSkipNow), before = REX_LOAD_U8(pad + kSkipBefore);
  const uint32_t skips = REX_LOAD_U32(kSceneSkips);
  REX_STORE_U8(pad + kSkipNow, 255);
  REX_STORE_U8(pad + kSkipBefore, 0);
  ctx.r3.u64 = manager;
  __imp__sub_822B4F08(ctx, base);
  REX_STORE_U8(pad + kSkipNow, now);
  REX_STORE_U8(pad + kSkipBefore, before);
  if (REX_LOAD_U32(kSceneSkips) != skips) {
    REXLOG_INFO("[mpayne3_cutscenes] {} skipped at {:.1f} s", name, at);
    skipped = true;  // it goes to its end and may stay there for a second or more: once is enough
  }
}
