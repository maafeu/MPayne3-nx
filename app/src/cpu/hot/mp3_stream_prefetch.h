// MPayne3-nx (2026-12-15): the mixer's voices prefetched from the order of the last pass (timing only: no result changes).
//
// WHY
//   In the later chapters about 60 % of every thread's samples sit on a load. The sound mixer is the clearest case: every
//   5.3 ms it walks its voices (some 465 objects a pass in the fire; sub_82FE9CC0's loop calls each one's process
//   function), and each one's memory, spread over the heap, has left the caches since the last pass. One load a pointer
//   holds 26-57 % of the small functions' time (sub_82FDC130's first read of +188, sub_83005F90's of its source, the pool
//   loop's of the next voice): together some 6 % of a core.
//
// THE CHANGE
//   The walk touches nearly the same addresses in the same order each pass. The patched copies note them: Mark(voice) at
//   the start of a voice, Note(address) before the loads that miss. The notes go into a ring, the marks into another with
//   their place in the first; each note prefetches the address that came `ahead` notes later in the last pass. The marks
//   keep the two passes together: the next mark is expected to be the one after the last pass's mark (or one of the
//   next few, when a voice is gone); only when it is not does a table (every 8th mark is in it) find the place again.
//   An address that is stale costs a prefetch of a line nobody reads; a prefetch cannot fault and writes nothing the
//   game can see. The mixer's thread alone runs these functions (a second one would only spoil the order).
//   (The first form had a table of 512 voices and no marks: it found 20 % of them again.)
//
// THE KEYS
//   mpayne3_mixer_prefetch (true) and mpayne3_mixer_prefetch_ahead (16 notes). In-run A/B 976: its off half notes
//   nothing. app/src/mpayne3_stream.cpp defines them; tools/mp3_patch_mixer_stream.py puts the calls into the copies.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>
#include <type_traits>

namespace mpayne3::stream {

constexpr uint32_t kRing = 16384;  // notes: a pass has some 6,000
constexpr uint32_t kMarks = 2048;
constexpr uint32_t kTable = 1024;  // marks' numbers, by voice (every 8th mark)

struct alignas(64) Stream {
  uint32_t active = 0;
  uint32_t head = 0;    // notes made
  uint32_t cursor = 0;  // where the last pass was at this point
  uint32_t ahead = 16;
  uint32_t last = 0;
  uint32_t marks = 0;     // marks made
  uint32_t expected = 0;  // the mark of the last pass that should come next
  uint32_t found = 0, searched = 0, reported = 0;
  struct MarkAt {
    uint32_t voice, at;
  };
  alignas(64) MarkAt mark[kMarks]{};
  alignas(64) uint32_t ring[kRing]{};
  alignas(64) uint32_t table[kTable]{};
};
extern Stream g_mixer;

bool MixerOn();
void MixerReport();  // (cold) now and again: voices found again, notes a voice

[[gnu::always_inline]] inline void Fetch(const uint8_t* base, uint32_t ea) {
#if defined(REX_PHYS_HOST_OFFSET)
  __builtin_prefetch(base + ea + REX_PHYS_HOST_OFFSET(ea));
#else
  __builtin_prefetch(base + ea);
#endif
}

[[gnu::always_inline]] inline void Note(const uint8_t* base, uint32_t ea) {
  Stream& s = g_mixer;
  if (!s.active || ((ea ^ s.last) >> 6) == 0) return;
  s.last = ea;
  s.ring[s.head++ % kRing] = ea;
  Fetch(base, s.ring[(s.cursor++ + s.ahead) % kRing]);
}

// Every line of [ea, ea + bytes).
[[gnu::always_inline]] inline void NoteSpan(const uint8_t* base, uint32_t ea, uint32_t bytes) {
  if (!g_mixer.active) return;
  for (uint32_t p = ea & ~63u; p < ea + bytes; p += 64) Note(base, p);
}

// Where the voice was in the last pass: its mark's number, or ~0u.
inline uint32_t Place(Stream& s, uint32_t voice) {
  for (uint32_t i = 0; i < 6; ++i)
    if (s.mark[(s.expected + i) % kMarks].voice == voice) return s.expected + i;
  ++s.searched;
  const uint32_t n = s.table[(voice * 0x9E3779B1u) >> 22];
  static_assert(kTable == 1u << 10);
  return s.mark[n % kMarks].voice == voice ? n : ~0u;
}

inline void Mark(const uint8_t* base, uint32_t voice) {
  Stream& s = g_mixer;
  s.active = MixerOn();
  if (!s.active) return;
  const uint32_t n = Place(s, voice);
  // (not the mark being made, nor one whose notes are gone or about to go)
  if (n != ~0u && s.marks - n - 1u < kMarks - 16u && s.head - s.mark[n % kMarks].at < kRing - 512u) {
    ++s.found;
    const uint32_t at = s.mark[n % kMarks].at;
    s.expected = n + 1;
    if (s.cursor != at) {  // another length than the last pass: what the notes before this one would have fetched
      s.cursor = at;
      for (uint32_t i = 1; i < s.ahead; ++i) Fetch(base, s.ring[(at + i) % kRing]);
    }
  }
  s.mark[s.marks % kMarks] = {voice, s.head};
  if ((s.marks & 7) == 0) s.table[(voice * 0x9E3779B1u) >> 22] = s.marks;
  s.last = voice;
  s.ring[s.head++ % kRing] = voice;
  Fetch(base, s.ring[(s.cursor++ + s.ahead) % kRing]);
  if ((++s.marks & 0x3FFFFF) == 1 || s.marks == 100000) [[unlikely]] MixerReport();
}

}  // namespace mpayne3::stream
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
