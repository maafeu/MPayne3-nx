// MPayne3-nx (2026-12-15): the triangles of a mesh bound near a point, in vectors (exact): the walk through the bound's
// box tree (sub_82F22C88) and the loop that copies the triangles found (sub_82912AA0).
//
// THE GAME
//   In the fire (chapter 10) the main thread asks every frame for the level's triangles around points: 3.6 % of a core
//   in the walk and 3.1 % in the copying loop, a tenth of the main thread. No other chapter measured does it.
//
//   sub_82F22C88(r3 the tree, r4 the query): the tree has subtrees of 16 bytes (+96, their number at +102: a box of six
//   int16, least and greatest; the first node at +12, the one after the last at +14) and nodes of 16 bytes (+0: the same
//   box; +12 a leaf's first polygon, or how many nodes to go on by when an inner node is missed; +14 a leaf's number of
//   polygons, 0 for an inner node). The query: +0 its results, +4 the bound, +16 and +32 its box in floats, +48 and +54
//   in the tree's int16. A box is met when least <= greatest both ways on the three axes. Of a leaf that is met each
//   polygon is tested (sub_82F21E18): a triangle (the low two bits of the byte at +3 are 0) by its own box, every other
//   one is taken; the numbers of those taken go to the results' list (+100) up to its capacity (+104).
//
//   sub_82912AA0's loop: for each polygon found, from the last to the first, the three corners (int16, times the bound's
//   scale at +128, plus its offset at +144) and the normal (the cross product over twice the area at the polygon's +0)
//   go through a matrix into a record of 96 bytes. It does all that for the polygons beyond the caller's limit too, and
//   then leaves them out.
//
// THE CHANGE
//   The walk: a node's six comparisons are two on eight lanes (the original: about forty instructions and six branches).
//   A triangle's box is the least and greatest of its corners, which holds for the original's "one corner above, one
//   below" on every axis while the corners are numbers (declined when the scale or the offset is not finite).
//   The copying: the corners are made once (the original makes them twice), what does not change in the loop is loaded
//   once, and the polygons beyond the limit are not worked on.
//   Every number is made by the same operations in the same order: a * b + c with one rounding, the dot products' pairs
//   ((x + y) + (z + w)), the reciprocal estimate (the port's own REX_VREFP), flush to zero on.
//   Declined (the original statements run): a range across 0xE0000000 or the address space's end, a scale or offset that
//   is not finite, the game's lane masks not yet what they are set to at its start.
//   Not reproduced: what the originals leave in volatile registers other than r3 and below the stack pointer, and the
//   loop's scratch in its own frame.
//   The pages written are marked by the caller (the patch's REX_CARD lines).
//
// THE KEYS
//   mpayne3_bound (true; exact) and mpayne3_bound_verify (false: make the results in buffers, let the originals run,
//   compare; a count every 60 s). In-run A/B 973: its off half runs the originals. app/src/mpayne3_bound.cpp has the keys
//   and the functions; tools/mp3_patch_bound.py puts the calls into app/generated/hot/n_82F22C88.h and the generated
//   sub_82912AA0.
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

namespace mpayne3::bound {

// The guest's memory: base, and where 0xE0000000 is (REX_RAW_ADDR; that range may lie 4 KB further on).
struct Memory {
  uint8_t* base;
  uint8_t* high;
  uint8_t* At(uint32_t ea) const { return ea < 0xE0000000u ? base + ea : high + (ea - 0xE0000000u); }
};

// What the walk wrote, for the pages' marks: `bytes` of the list from `list` on and the count's two at `count`.
// (The patched files hold these two structures and the four calls as plain declarations, not this header: a function
// body in front of theirs would number their functions anew and part them from their trained profile.)
struct Walked {
  uint32_t r3;  // what the original leaves there
  uint32_t list, bytes, count;
  bool check;  // the verify mode: call WalkCheck after the original
};

// All want flush to zero on; base and high as in Memory. True: done. False: run the original.
bool Walk(uint8_t* base, uint8_t* high, uint32_t tree, uint32_t query, Walked* out);
void WalkCheck(uint8_t* base, uint8_t* high, uint32_t query, uint32_t r3);

struct Triangles {
  uint32_t bound;    // r30
  uint32_t list;     // r3: the polygons' numbers, int16 ...
  uint32_t start;    // ... from this one on
  uint32_t last;     // r28: the normal's place (+64) in the last polygon's record
  int32_t count;     // r29 + 1
  int32_t end;       // r23 + 1: the last polygon's record number, plus one
  int32_t limit;     // r17
  uint32_t normal;   // r19: the normal of a number that is no polygon's
  uint32_t value;    // f31 as a single's bits
  const float *x, *y, *z;  // v63, v62, v60: the matrix as the original holds it (the host's lane order)
  uint32_t from, to;  // out: the records written, [from, to)
  bool check;         // out: the verify mode: call CopyCheck after the original
};
bool Copy(uint8_t* base, uint8_t* high, Triangles* t);
void CopyCheck(uint8_t* base, uint8_t* high);

// The cores, without keys.
// WalkRun puts up to `room` numbers at `list` and returns how many, -1 when declined.
int32_t WalkRun(const Memory& m, uint32_t tree, uint32_t query, uint8_t* list, int32_t room, uint32_t* r3);
// CopyRun makes the records of the polygons [0, n) of the list at `first` (a record is 96 bytes).
bool CopyRun(const Memory& m, const Triangles& t, int32_t n, uint8_t* first);

}  // namespace mpayne3::bound
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
