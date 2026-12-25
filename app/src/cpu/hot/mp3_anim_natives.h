// MPayne3-nx (2026-12-14): the animation track decoder, sub_82D484B8, as one native loop (exact).
//
// THE GAME
//   sub_82D484B8 (r3 a track, r4 a frame, r5 and r6 two floats) gives an animation channel's value at a frame and at
//   the frame after it. The track: +0 a scale and +4 an offset (singles), +8 A, +9 B, +10 k, +11 C (bytes), then
//   from +12 three bit arrays. A bit position p is bit p & 31 of the big-endian word p >> 5; a field is read as 32
//   bits from p out of two words joined low word first (two loads, two byte swaps, a shift):
//     1. C fields of A bits from +12: block b's first key's bit position in array 3;
//     2. C fields of B bits after it (word aligned): block b's first value;
//     3. the keys after it (word aligned): for every key after a block's first one, z zero bits and a one (any z),
//        k bits reversed (the table at 0x820ECA00 is the 8-bit reversal), so v = (z << k) | those bits, then a sign
//        bit when v is not 0; the key adds +-v to a velocity (0 at the block's start) and the velocity to the value.
//   Every call decodes from its block's start (block frame >> 5, mask table 0x820ECB00 for A and B) through key
//   (frame & 31) + 1, about 16 keys a call, each key two field reads; a switch on k (0-15, and one general form above
//   15) holds the same loop 17 times. The value at frame & 31 == 31's next frame is the next block's first value. The
//   outputs: *r5 = prev * scale + offset and *r6 = next * scale + offset (the integers made singles, then fmadds),
//   after the 64-bit integer of each is stored at r1 - 112 (the next first, then the previous one, which stays there).
//   The run's first instructions read the time base into that same slot, written over before the function returns.
//   About 15 % of a core in the nightclub (a quarter of each of the three job workers): docs/MPayne3-notes.md, "The
//   track decoder sub_82D484B8".
//
// THE CHANGE
//   One loop for every k from 0 to 31 that holds 64 bits of array 3 in a register (its current word and the next)
//   and loads one word when a read moves into the next word: the words loaded are the ones the original's reads load
//   (a read at p loads words p >> 5 and p >> 5 + 1; this loads the second of them only when a read needs it, never
//   after the last read). The k bits are reversed with the A57's rbit (one instruction; on other hosts the guest's own
//   table) after the table has been checked once to be the 8-bit reversal (else the native stays off). The header,
//   the two fields of arrays 1 and 2, the mask table, the floats, the stores (with their cards) and the stack slot are
//   the original's, through the same macros, in the same translation unit (its flags: tools/mp3_patch_track.py puts
//   this into the generated file).
//   Declined before anything is written (the original then runs as it is): k above 31 (the original's general form
//   shifts by 32 or more there), and a run of more than kTrackMaxRun zero bits (the original reads on).
//   Registers: the original leaves r0, r3, r4, r7-r12, f0, f5-f13, ctr, xer and cr6 as scratch (volatile under the
//   ABI; its callers set r3-r6 for every call and read the two floats from memory); the native writes none of them,
//   as the other hand natives (app/src/cpu/hot/banjo_hand_natives.h). r1, r5, r6 and the non-volatile registers are
//   left as the original leaves them.
//
// THE KEYS
//   mpayne3_track_native (true; exact) and mpayne3_track_verify (false: decode natively, run the original too, compare
//   the two floats' bits and the stack slot; the first mismatches and a count every 60 s in the log, with the keys
//   decoded and the k seen). app/src/mpayne3_anim.cpp defines them.
//
// Guest addresses may be named in this folder only (tools/direct_calls.py, tools/localize_native.py).
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <atomic>
#include <cstdint>

namespace mpayne3::anim {

// app/src/mpayne3_anim.cpp: 0 not read yet, 1 off, 2 on, 3 on and verify.
extern uint8_t g_track_state;
// Reads the keys and checks the reversal table (256 bytes at host address rev); returns the state.
uint8_t TrackInit(const uint8_t* rev);
// verify: one call's comparison (want: the original's results, got: the native's; declined: the native declined).
void TrackVerify(uint32_t track, uint32_t frame, uint32_t k, uint32_t keys, bool declined, const uint32_t want[3],
                 const uint32_t got[3]);
bool& TrackInside();  // verify: the original's own call, run from the native (declines at once)

inline constexpr uint32_t kTrackMaskTable = 0x820ECB00;  // u32 (1 << n) - 1 for n = 0..32 (lwzx at A * 4, B * 4)
inline constexpr uint32_t kTrackRevTable = 0x820ECA00;   // u8 the 8-bit reversal of each byte
inline constexpr uint32_t kTrackMaxRun = 4096;           // zero bits of one key's prefix before the native declines

// app/src/mpayne3_track_tables.cpp (2026-12-17): the other loops over the keys, for tracks with k up to g_track_most_k
// (cpu/hot/mp3_track_tables.h); keys: the host address of array 3. False: the loop below does the track. The tick reads
// the key and the in-run A/B.
extern std::atomic<int32_t> g_track_most_k;
void TrackLoopTick();
bool TrackDecodeFast(const uint8_t* keys, uint32_t pos, uint32_t value, uint32_t k, uint32_t last, uint32_t& prev,
                     uint32_t& next);

}  // namespace mpayne3::anim

// The native itself needs the generated code's macros (renut_pch.h): only the generated file that holds the decoder
// includes this with them (tools/mp3_patch_track.py); app/src/mpayne3_anim.cpp sees the declarations above only.
#if defined(REX_LOAD_U32) && defined(REX_STORE_D_U32_C) && defined(REX_FMADDS_KNOWN)

namespace mpayne3::anim {

struct TrackOut {
  uint32_t prev;  // the value at the frame (r9 at the original's end)
  uint32_t next;  // the value at the frame after it (r30)
  uint32_t keys;  // keys decoded (verify's count)
};

// The low k bits of x in reverse order (k = 0..31).
[[gnu::always_inline]] inline uint32_t TrackReverse(uint32_t x, uint32_t k, [[maybe_unused]] uint8_t* base) {
  if (k == 0) return 0;
#if defined(__aarch64__)
  uint32_t r;
  __asm__("rbit %w0, %w1" : "=r"(r) : "r"(x));
#else
  const uint32_t r = (uint32_t(REX_LOAD_U8(kTrackRevTable + (x & 0xFF))) << 24) |
                     (uint32_t(REX_LOAD_U8(kTrackRevTable + ((x >> 8) & 0xFF))) << 16) |
                     (uint32_t(REX_LOAD_U8(kTrackRevTable + ((x >> 16) & 0xFF))) << 8) |
                     uint32_t(REX_LOAD_U8(kTrackRevTable + (x >> 24)));
#endif
  return r >> (32 - k);
}

// 32 bits from bit `bit` of the array at `start`, masked (the original's two-word field read).
[[gnu::always_inline]] inline uint32_t TrackField(uint8_t* base, uint32_t start, uint32_t bit, uint32_t mask) {
  const uint32_t a = start + ((bit >> 3) & 0x1FFFFFFCu);
  const uint64_t w = uint64_t(REX_LOAD_U32(a)) | (uint64_t(REX_LOAD_U32(a + 4)) << 32);
  return uint32_t(w >> (bit & 31)) & mask;
}

// Decodes the track at r3 for `frame`; false: declined (nothing read past the header and the fields needs undoing:
// nothing has been written).
inline bool TrackDecode(uint8_t* base, uint32_t r3, uint32_t frame, TrackOut& out) {
  const uint32_t a_bits = REX_LOAD_U8(r3 + 8), b_bits = REX_LOAD_U8(r3 + 9);
  const uint32_t k = REX_LOAD_U8(r3 + 10), c = REX_LOAD_U8(r3 + 11);
  if (k > 31) [[unlikely]]
    return false;
  const uint32_t block = frame >> 5, last = frame & 31;
  const uint32_t arr1 = r3 + 12;
  const uint32_t arr2 = r3 + ((((a_bits * c + 31) >> 5) + 3) << 2);  // r26
  const uint32_t arr3 = arr2 + (((b_bits * c + 31) >> 3) & 0x1FFFFFFCu);
  const uint32_t mask_b = REX_LOAD_U32(kTrackMaskTable + b_bits * 4);
  uint32_t pos = TrackField(base, arr1, a_bits * block, REX_LOAD_U32(kTrackMaskTable + a_bits * 4));
  uint32_t value = TrackField(base, arr2, b_bits * block, mask_b);
  if (int32_t(k) <= g_track_most_k.load(std::memory_order_relaxed) &&
      TrackDecodeFast(reinterpret_cast<const uint8_t*>(REX_RAW_ADDR(arr3)), pos, value, k, last, out.prev, out.next)) [[likely]] {
    if (last == 31)
      out.next = TrackField(base, arr2, b_bits * (block + 1), mask_b);
    out.keys = last + 1;
    return true;
  }
  uint32_t vel = 0, prev = value;

  uint32_t word = pos >> 5, off = pos & 31;
  uint64_t bits = uint64_t(REX_LOAD_U32(arr3 + (word << 2))) | (uint64_t(REX_LOAD_U32(arr3 + (word << 2) + 4)) << 32);
  // off < 64 on entry; afterwards off < 32 and `bits` holds words `word` and `word` + 1.
  auto settle = [&]() __attribute__((always_inline)) {
    if (off >= 32) {
      off -= 32;
      ++word;
      bits = (bits >> 32) | (uint64_t(REX_LOAD_U32(arr3 + (word << 2) + 4)) << 32);
    }
  };
  for (uint32_t i = 0; i <= last; ++i) {
    settle();  // only here and before the reads below: never a word past the original's last read
    uint32_t window = uint32_t(bits >> off);
    uint32_t run = 0;
    while (window == 0) [[unlikely]] {
      run += 32;
      if (run > kTrackMaxRun)
        return false;
      off += 32;
      settle();
      window = uint32_t(bits >> off);
    }
    const uint32_t t = uint32_t(__builtin_ctz(window));
    off += t + 1;
    settle();
    const uint64_t after = bits >> off;  // 33 bits or more: the k bits and the sign
    const uint32_t v = ((run + t) << k) | TrackReverse(uint32_t(after), k, base);
    const uint32_t negative = uint32_t(after >> k) & 1;
    off += k + (v != 0);
    vel += negative ? 0u - v : v;
    prev = value;
    value += vel;
  }
  if (last == 31)
    value = TrackField(base, arr2, b_bits * (block + 1), mask_b);
  out.prev = prev;
  out.next = value;
  out.keys = last + 1;
  return true;
}

// The outputs' bits as the original makes them: [0] *r5, [1] *r6, [2] the stack slot's low word.
[[gnu::always_inline]] inline void TrackFloats(PPCContext& __restrict ctx, uint8_t* base, uint32_t r3,
                                               const TrackOut& out, uint32_t bits[3]) {
  ctx.fpscr.disableFlushMode();
  const double offset = double(REX_LOAD_D_F32(r3, 4));
  const double scale = double(REX_LOAD_D_F32(r3, 0));
  const double next = double(float(double(int64_t(int32_t(out.next)))));
  const double prev = double(float(double(int64_t(int32_t(out.prev)))));
  const float f5 = float(REX_FMADDS_KNOWN(next, scale, offset));
  const float f6 = float(REX_FMADDS_KNOWN(prev, scale, offset));
  __builtin_memcpy(&bits[0], &f6, 4);
  __builtin_memcpy(&bits[1], &f5, 4);
  bits[2] = out.prev;
}

// In front of the generated decoder: true when it has done the call (the original returns at once). `original` is
// the generated decoder itself (verify runs it).
template <typename Original>
[[gnu::noinline]] bool DecodeTrack(PPCContext& __restrict ctx, uint8_t* base, Original original) {
  uint8_t state = g_track_state;
  if (state == 0) [[unlikely]]
    state = TrackInit(base + kTrackRevTable);
  if (state == 1)
    return false;
  const uint32_t r3 = ctx.r3.u32, frame = ctx.r4.u32;
  TrackOut out;
  if (state == 2) [[likely]] {
    if (!TrackDecode(base, r3, frame, out)) [[unlikely]]
      return false;
    uint32_t bits[3];
    TrackFloats(ctx, base, r3, out, bits);
    REX_STORE_D_U64(ctx.r1.u32, -112, uint64_t(int64_t(int32_t(bits[2]))));
    REX_STORE_D_U32_C(ctx.r5.u32, 0, bits[0]);
    REX_STORE_D_U32_C(ctx.r6.u32, 0, bits[1]);
    return true;
  }
  // Verify: the native's results, then the original's (the same call, run as it is), compared.
  bool& inside = TrackInside();
  if (inside)
    return false;
  const uint32_t k = REX_LOAD_U8(r3 + 10);
  const bool done = TrackDecode(base, r3, frame, out);
  uint32_t got[3] = {0, 0, 0};
  if (done)
    TrackFloats(ctx, base, r3, out, got);
  inside = true;
  original(ctx, base);
  inside = false;
  const uint32_t want[3] = {REX_LOAD_D_U32(ctx.r5.u32, 0), REX_LOAD_D_U32(ctx.r6.u32, 0),
                            uint32_t(REX_LOAD_D_U64(ctx.r1.u32, -112))};
  TrackVerify(r3, frame, k, done ? out.keys : 0, !done, want, got);
  return true;
}

}  // namespace mpayne3::anim

#endif
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
