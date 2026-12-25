// MPayne3-nx (2026-12-17): the animation track decoder's keys, two other loops for them (exact): the shortest keys several at
// a time from a table (TrackShort, k 0 and 1), the others one by one without unpredictable branches (TrackPlain, below).
//
// app/src/cpu/hot/mp3_anim_natives.h has the format: a key is z zero bits, a one, k bits low first and reversed, and a
// sign bit when v = (z << k) | those bits is not 0; v is added to a velocity, the velocity to the value. About 17 keys a
// track are read from the block's start; half of the tracks have k 0 or 1 (k = 0: two bits a key, 81 % of them v = 0). There
// the next bits of the stream index a table that says how many whole keys they hold (n), how many bits those take, the sum
// of their v (s1) and the sum of the running sums (s2): value += n * velocity + s2, velocity += s1. The numbers wrap as the
// key-by-key sums do (all are sums modulo 2^32). A key that does not fit the table's bits, and the last one or ones of the
// track (the value before the last key is an output), are read one by one as before. No word is loaded that the first loop
// would not load.
//
// On the console, ns a track (runs of 17 keys; first loop, tables, TrackPlain): k 0: 198, 116, 187; k 1: 237, 198, 228;
// k 2: 266, 289, 256; k 4: 322, 436, 304; k 8: 344, -, 334. docs/MPayne3-notes.md, "The track decoder once more".
//
// Word(i) gives word i of the key stream (a big-endian word of the guest).
#pragma once
// MPayne3-nx (2026-12-18, the sync with the ultimate base at 14672d47): the Switch build defines `ctx` as a macro for the
// registers at x27 (tools/fixed_ctx.py, sdk/include/rex/ppc/fixed_ctx_on.h, game-code idea 267) in front of each machine
// copy's declarations and at the end of each generated header. This header can be read after it (a patch's include in a
// copy or a generated file): its own `ctx` names (parameters) are kept as they are; the macro is back at the end.
#pragma push_macro("ctx")
#undef ctx

#include <cstdint>

namespace mpayne3::anim {

struct TrackRun {
  uint32_t prev, next;
  bool ok;  // false: a run of zero bits above the limit (nothing written)
};

struct TrackTables {
  static constexpr uint32_t kMost = 1;                  // k above it: TrackPlain is faster
  static constexpr uint32_t kBits[kMost + 1] = {8, 9};  // the table's index
  static constexpr uint32_t kStart[kMost + 1] = {0, 256};
  // One number an entry: bits 0-5 how many bits the keys take (a shift by the entry itself uses just these), 6-11 how
  // many keys, 16-23 s1, 24-31 s2 (both signed).
  alignas(64) uint32_t entry[768];

  constexpr TrackTables() : entry{} {
    for (uint32_t k = 0; k <= kMost; ++k) {
      const uint32_t width = kBits[k];
      for (uint32_t x = 0; x < (1u << width); ++x) {
        uint32_t at = 0, n = 0;
        int32_t s1 = 0, s2 = 0;
        for (;;) {
          uint32_t p = at, z = 0, low = 0;
          while (p < width && !(x >> p & 1)) ++p, ++z;
          if (p + 1 + k > width) break;  // (the one and the k bits)
          ++p;
          for (uint32_t i = 0; i < k; ++i) low = low << 1 | (x >> p++ & 1);
          int32_t v = int32_t(z << k | low);
          if (v != 0) {
            if (p >= width) break;  // (the sign)
            if (x >> p++ & 1) v = -v;
          }
          at = p;
          ++n;
          s1 += v;
          s2 += s1;
        }
        if (s1 < -128 || s1 > 127 || s2 < -128 || s2 > 127) __builtin_trap();  // (no constant then: it does not compile)
        entry[kStart[k] + x] = at | n << 6 | uint32_t(s1 & 255) << 16 | uint32_t(s2 & 255) << 24;
      }
    }
  }
};

// Keys 0 to last of a block whose first key is at bit `pos` and whose first value is `value`; k up to kMost.
template <typename WordAt, typename Reverse>
[[gnu::always_inline]] inline TrackRun TrackShort(const TrackTables& tables, uint32_t pos, uint32_t value, uint32_t k,
                                                  uint32_t last, uint32_t most_zeros, WordAt&& Word, Reverse&& Rev) {
  const uint32_t* table = tables.entry + TrackTables::kStart[k];
  __asm__("" : "+r"(table));  // (kept as an address: else the start is added to every index again)
  const uint32_t mask = (1u << TrackTables::kBits[k]) - 1;
  uint32_t vel = 0, word = pos >> 5, left = last;  // left: the keys after the next one
  // `bits` holds the stream from the next key's first bit on, `have` of them; from 33 to 64 after settle(), and word
  // `word` + 1 is the last one loaded.
  uint64_t bits = (uint64_t(Word(word)) | uint64_t(Word(word + 1)) << 32) >> (pos & 31);
  uint32_t have = 64 - (pos & 31);
  const auto settle = [&]() __attribute__((always_inline)) {
    if (have <= 32) {
      ++word;
      bits |= uint64_t(Word(word + 1)) << have;
      have += 32;
    }
  };
  const auto take = [&](uint32_t n) __attribute__((always_inline)) {  // (up to 32)
    bits >>= n;
    have -= n;
  };
  for (;;) {
    settle();
    const uint32_t e = table[uint32_t(bits) & mask];
    const uint32_t n = e >> 6 & 63;
    if (n - 1 < left) [[likely]] {  // (1 to `left` keys: the last one stays)
      value += n * vel + uint32_t(int32_t(e) >> 24);
      vel += uint32_t(int32_t(int8_t(e >> 16)));
      left -= n;
      bits >>= (e & 63);
      have -= e & 63;
      continue;
    }
    uint32_t window = uint32_t(bits), run = 0;
    while (window == 0) [[unlikely]] {
      run += 32;
      if (run > most_zeros) return {0, 0, false};
      take(32);
      settle();
      window = uint32_t(bits);
    }
    const uint32_t t = uint32_t(__builtin_ctz(window));
    take(t + 1);
    settle();
    const uint32_t v = (run + t) << k | Rev(uint32_t(bits), k);
    const uint32_t negative = 0u - (uint32_t(bits >> k) & uint32_t(v != 0));
    take(k + (v != 0));
    vel += (v ^ negative) - negative;
    if (left == 0) return {value, value + vel, true};
    value += vel;
    --left;
  }
}

// The same keys one by one without a branch that depends on them (k up to 19). A key takes t + 2 + k bits, one less when v
// is 0, and that is so just when its first k + 1 bits are a one and k zeros: the next key's place is known after five
// steps, before v is. The sign is arithmetic; only a new word is a branch. The value before the last key is the last
// value less the velocity. A key of more than 32 bits is read in steps, as TrackShort reads its long ones (6 % of the
// real tracks have one).
template <typename WordAt, typename Reverse>
[[gnu::always_inline]] inline TrackRun TrackPlain(uint32_t pos, uint32_t value, uint32_t k, uint32_t last,
                                                  uint32_t most_zeros, WordAt&& Word, Reverse&& Rev) {
  uint32_t vel = 0, word = pos >> 5, have = 64 - (pos & 31);
  uint64_t bits = (uint64_t(Word(word)) | uint64_t(Word(word + 1)) << 32) >> (pos & 31);
  const uint64_t small = (uint64_t(2) << k) - 1;
  const uint32_t whole = k + 2;
  const auto settle = [&]() __attribute__((always_inline)) {
    if (have <= 32) {
      ++word;
      bits |= uint64_t(Word(word + 1)) << have;
      have += 32;
    }
  };
  for (uint32_t left = last + 1; left != 0; --left) {
    settle();
    uint32_t t = uint32_t(__builtin_ctzll(bits | uint64_t(1) << 63));
    uint32_t v, negative;
    if (t + whole <= 32) [[likely]] {  // (at most 32: with 33 gone of 33, one word would not be enough)
      const uint32_t take = t + whole - uint32_t((bits & small) == 1);
      const uint64_t after = bits >> t >> 1;
      v = t << k | Rev(uint32_t(after), k);
      negative = 0u - (uint32_t(after >> k) & 1);
      bits >>= take;
      have -= take;
    } else {
      uint32_t run = 0;
      while (uint32_t(bits) == 0) {
        run += 32;
        if (run > most_zeros) return {0, 0, false};
        bits >>= 32;
        have -= 32;
        settle();
      }
      t = uint32_t(__builtin_ctz(uint32_t(bits)));
      bits = bits >> t >> 1;
      have -= t + 1;
      settle();
      v = (run + t) << k | Rev(uint32_t(bits), k);
      negative = 0u - (uint32_t(bits >> k) & 1);
      bits >>= k + uint32_t(v != 0);
      have -= k + uint32_t(v != 0);
    }
    vel += (v ^ negative) - negative;
    value += vel;
  }
  return {value - vel, value, true};
}

// The first loop (cpu/hot/mp3_anim_natives.h's TrackDecode has it in place), here for the comparison of the three.
template <typename WordAt, typename Reverse>
[[gnu::always_inline]] inline TrackRun TrackFirst(uint32_t pos, uint32_t value, uint32_t k, uint32_t last,
                                                  uint32_t most_zeros, WordAt&& Word, Reverse&& Rev) {
  uint32_t vel = 0, prev = value, word = pos >> 5, off = pos & 31;
  uint64_t bits = uint64_t(Word(word)) | uint64_t(Word(word + 1)) << 32;
  const auto settle = [&]() __attribute__((always_inline)) {
    if (off >= 32) {
      off -= 32;
      ++word;
      bits = bits >> 32 | uint64_t(Word(word + 1)) << 32;
    }
  };
  for (uint32_t i = 0; i <= last; ++i) {
    settle();
    uint32_t window = uint32_t(bits >> off), run = 0;
    while (window == 0) [[unlikely]] {
      run += 32;
      if (run > most_zeros) return {0, 0, false};
      off += 32;
      settle();
      window = uint32_t(bits >> off);
    }
    const uint32_t t = uint32_t(__builtin_ctz(window));
    off += t + 1;
    settle();
    const uint64_t after = bits >> off;
    const uint32_t v = (run + t) << k | Rev(uint32_t(after), k);
    const uint32_t negative = uint32_t(after >> k) & 1;
    off += k + (v != 0);
    vel += negative ? 0u - v : v;
    prev = value;
    value += vel;
  }
  return {prev, value, true};
}

}  // namespace mpayne3::anim
#pragma pop_macro("ctx")  // MPayne3-nx (2026-12-18): see the top
