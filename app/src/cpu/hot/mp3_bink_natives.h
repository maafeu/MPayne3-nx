// MPayne3-nx (2026-12-15): the video decoder's 8x8 transform and its coefficient reader (exact; tools/mp3_patch_bink.py
// puts them into the machine copy of the plane decoder, sub_830C45E8).
//
// THE GAME
//   The fire chapter plays a movie all the time (Bink; the thread BinkAsy1, 37.7 % of a core docked). Two functions are
//   nearly all of it: the plane decoder sub_830C45E8 (26.5 %, with the transforms inlined) and sub_830CB728 (10.4 %),
//   which reads a block's coefficients. The transforms are sub_830CACC8 (a block: r3 the pixels, r4 the line's bytes,
//   r5 64 coefficients of 16 bits, r6 the quantiser's 64 words), sub_830CB000 (the same, each pixel twice, 16x16) and
//   sub_830CB3A8 (r6 the quantiser's number, r7 the other frame's block, r8 its line's bytes: added to those pixels).
//   Each value there is one scalar register, each product, sum and store one instruction: about 60 a column and 70 a
//   row, the 64 intermediate words through memory.
//
// THE CHANGE
//   The transform four columns at a time in vectors; a block with nothing below its first row (the transform gives
//   every row the same pixels) takes one row and repeats it. The reader with a 64-bit window, and the coefficients
//   written at their place at once instead of into a block of the function's own that is then copied. Exact:
//     - the transform is sums, products and arithmetic shifts of which only the low 32 bits are ever used: the same in
//       a lane of 32 bits. The pixel is bits 8 to 15 of the sum plus 127, as the stb takes it (no clamp there either).
//     - the column of a block whose rows 1 to 7 are zero gives eight times c0 * q0 >> 11: the game's own short cut, and
//       what the sums give (a product with 0 is 0).
//     - the reader loads a word of the stream when the original does (never one more, so it cannot run past the end of
//       the stream), and leaves the same word, pointer and count behind. Its list of open groups is the original's,
//       byte for byte; it can hold 4 + 63 entries below its start and 12 above by construction.
//     - declined: a range that crosses 0xE0000000 or the address space's end, lines nearer than the block is wide, the
//       other frame's block over the block written, a reader's word with bits above its count.
//   Not reproduced: what the originals leave in volatile registers and below the stack pointer, and the home slot where
//   sub_830CB728 keeps r3. The plane decoder reads none of them (it loads r3 to r11 again before every use).
//   The pages written are marked by the caller (the patch's REX_CARD lines).
//
// THE KEYS
//   mpayne3_bink (true; exact), mpayne3_bink_prefetch (true; Ahead below) and mpayne3_bink_verify (false: make the
//   result in a buffer, let the original run, compare; a count every 60 s). In-run A/B 987: its off half runs the
//   originals without the prefetch; 980: without the prefetch only. app/src/mpayne3_bink.cpp has the keys and the
//   functions (they are called, not inlined into the copy).
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

namespace mpayne3::bink {

// kMode of the pixels: put the block, put it doubled, add it to the other frame's block.
enum : int { kPut = 0, kTwice = 1, kAdd = 2 };

// The guest's memory: base, and where 0xE0000000 is (REX_RAW_ADDR; that range may lie 4 KB further on).
struct Memory {
  uint8_t* base;
  uint8_t* high;
  uint8_t* At(uint32_t ea) const { return ea < 0xE0000000u ? base + ea : high + (ea - 0xE0000000u); }
};

// The three transforms. True: the block is written, and the caller marks its pages. False: run the original; with *check
// set (the verify mode) call BlockCheck after it, on the same thread.
bool Block(const Memory& m, int mode, uint32_t dst, uint32_t stride, uint32_t coefs, uint32_t quant, uint32_t src,
           uint32_t src_stride, bool* check);
void BlockCheck(const Memory& m, int mode, uint32_t dst, uint32_t stride);
constexpr uint32_t kMaxStride = 4096;  // so that the pages between the first and the last line all hold one

// sub_830CB728: r3 the 64 coefficients (the first is the caller's and stays), r4 the reader: its word, its pointer, the
// count of bits left in the word.
bool Coefs(const Memory& m, uint32_t out, uint32_t reader, bool* check);
void CoefsCheck(const Memory& m, uint32_t out, uint32_t reader);

// The plane decoder's loop over a line of blocks reads and writes eight lines of pixels of two frames at once, sixteen
// streams that the core's prefetcher does not follow: each block prefetches one line of both, 64 bytes ahead (eight
// blocks, all eight lines). dst, src: the block's place in both frames; at: dst's guest address. No effect but time.
bool AheadOn();  // mpayne3_bink_prefetch, asked once a plane
[[gnu::always_inline]] inline void Ahead(const uint8_t* dst, const uint8_t* src, uint32_t stride, uint32_t at) {
  const uint64_t down = uint64_t(at >> 3 & 7) * stride;
  __builtin_prefetch(dst + 64 + down, 1);
  __builtin_prefetch(src + 64 + down, 0);
}

// The cores, without keys (tools/tests/bink_test.cpp runs them against the original instructions).
void BlockPixels(int mode, uint8_t* dst, int64_t stride, const uint8_t* coefs, const uint8_t* quant, const uint8_t* src,
                 int64_t src_stride);
// word, left: the reader's word and the bits left in it; at: the next word of the stream, moved on. False: not taken
// (nothing written: the word has bits above its count).
bool ReadCoefs(uint8_t* out, uint32_t* word, uint32_t* left, const uint8_t** at);

}  // namespace mpayne3::bink
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
