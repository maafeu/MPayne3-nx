// MPayne3-nx (2026-12-15): the video decoder's transform and coefficient reader (app/src/cpu/hot/mp3_bink_natives.h has
// the description and what is declined; the copy is changed by tools/mp3_patch_bink.py).
#include "cpu/hot/mp3_bink_natives.h"

#include <cstdint>
#include <cstring>

#if !defined(MP3_BINK_TEST)
#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_bink, true, "MPayne3",
                    "The video decoder's 8x8 transform in vectors and its coefficient reader with a 64-bit window "
                    "(exact: app/src/cpu/hot/mp3_bink_natives.h). In-run A/B 987 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_bink_prefetch, true, "MPayne3",
                    "The video decoder prefetches the next 64 bytes of both frames, one line of pixels a block. In-run "
                    "A/B 980 (and 987) turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_bink_verify, false, "MPayne3",
                    "mpayne3_bink: make each result in a buffer, let the original run and compare the bytes (the first "
                    "mismatches and a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#endif

namespace mpayne3::bink {
namespace {

typedef uint32_t U4 __attribute__((vector_size(16)));
typedef int32_t S4 __attribute__((vector_size(16)));
typedef uint16_t H8 __attribute__((vector_size(16)));
typedef int16_t H4 __attribute__((vector_size(8)));
typedef uint8_t B16 __attribute__((vector_size(16)));
typedef uint64_t D2 __attribute__((vector_size(16)));

template <class V>
[[gnu::always_inline]] inline V Load(const void* p) {
  V v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
template <class V>
[[gnu::always_inline]] inline void Store(void* p, V v) {
  std::memcpy(p, &v, sizeof(v));
}

[[gnu::always_inline]] inline uint32_t Sra(uint32_t x, int n) { return uint32_t(int32_t(x) >> n); }
[[gnu::always_inline]] inline U4 Sra(U4 x, int n) { return U4(S4(x) >> n); }

// One pass: eight values in, eight out, modulo 2^32 (one value a T, or one a lane).
template <class T>
[[gnu::always_inline]] inline void Turn(const T (&s)[8], T (&d)[8]) {
  const T a0 = s[0] + s[4], a1 = s[0] - s[4], a2 = s[2] + s[6], a3 = Sra((s[2] - s[6]) * 2896u, 11) - a2;
  const T a4 = s[5] + s[3], a5 = s[5] - s[3], a6 = s[1] + s[7], a7 = s[1] - s[7];
  const T b0 = a4 + a6, b1 = Sra((a5 + a7) * 3784u, 11);
  const T b2 = Sra(a5 * uint32_t(-5352), 11) - b0 + b1;
  const T b3 = Sra((a6 - a4) * 2896u, 11) - b2;
  const T b4 = Sra(a7 * 2217u, 11) + b3 - b1;
  const T c0 = a0 + a2, c3 = a0 - a2, c1 = a1 + a3, c2 = a1 - a3;
  d[0] = c0 + b0;
  d[1] = c1 + b2;
  d[2] = c2 + b3;
  d[3] = c3 - b4;
  d[4] = c3 + b4;
  d[5] = c2 - b3;
  d[6] = c1 - b2;
  d[7] = c0 - b0;
}

[[gnu::always_inline]] inline void Across(const U4* r, U4* c) {  // 4x4: rows to columns
  const U4 t0 = __builtin_shufflevector(r[0], r[1], 0, 4, 2, 6), t1 = __builtin_shufflevector(r[0], r[1], 1, 5, 3, 7);
  const U4 t2 = __builtin_shufflevector(r[2], r[3], 0, 4, 2, 6), t3 = __builtin_shufflevector(r[2], r[3], 1, 5, 3, 7);
  c[0] = U4(__builtin_shufflevector(D2(t0), D2(t2), 0, 2));
  c[1] = U4(__builtin_shufflevector(D2(t1), D2(t3), 0, 2));
  c[2] = U4(__builtin_shufflevector(D2(t0), D2(t2), 1, 3));
  c[3] = U4(__builtin_shufflevector(D2(t1), D2(t3), 1, 3));
}

[[gnu::always_inline]] inline B16 Low(B16 a, B16 b) {  // zip1
  return __builtin_shufflevector(a, b, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
}
[[gnu::always_inline]] inline B16 High(B16 a, B16 b) {  // zip2
  return __builtin_shufflevector(a, b, 8, 24, 9, 25, 10, 26, 11, 27, 12, 28, 13, 29, 14, 30, 15, 31);
}
[[gnu::always_inline]] inline B16 Swap2(B16 v) {
  return __builtin_shufflevector(v, v, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
}
[[gnu::always_inline]] inline B16 Swap4(B16 v) {
  return __builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

[[gnu::always_inline]] inline uint32_t Be32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
[[gnu::always_inline]] inline uint32_t Be16s(const uint8_t* p) {  // sign extended
  uint16_t v;
  std::memcpy(&v, p, 2);
  return uint32_t(int32_t(int16_t(__builtin_bswap16(v))));
}

// Two lines of eight pixels (line 0 in the low half) to lines at, at + 1 of the block.
[[gnu::always_inline]] inline void Write(int mode, uint8_t* dst, int64_t stride, const uint8_t* src, int64_t src_stride,
                                         int at, B16 two) {
  if (mode == kTwice) {
    uint8_t* to = dst + 2 * at * stride;
    const B16 a = Low(two, two), b = High(two, two);
    Store(to, a);
    Store(to + stride, a);
    Store(to + 2 * stride, b);
    Store(to + 3 * stride, b);
    return;
  }
  if (mode == kAdd) {
    const uint8_t* from = src + at * src_stride;
    two += B16(D2{Load<uint64_t>(from), Load<uint64_t>(from + src_stride)});
  }
  Store(dst + at * stride, uint64_t(D2(two)[0]));
  Store(dst + (at + 1) * stride, uint64_t(D2(two)[1]));
}

template <int mode>
void Pixels(uint8_t* dst, int64_t stride, const uint8_t* coefs, const uint8_t* quant, const uint8_t* src,
            int64_t src_stride) {
  B16 row[8];
  for (int i = 0; i < 8; ++i) row[i] = Load<B16>(coefs + 16 * i);
  const D2 rest = D2(row[1] | row[2] | row[3] | row[4] | row[5] | row[6] | row[7]);
  if ((rest[0] | rest[1]) == 0) {
    // Nothing below the first row: each column is its first value eight times, so all rows are alike.
    uint64_t line;
    const uint32_t first = Sra(Be16s(coefs) * Be32(quant), 11);
    const D2 r0 = D2(row[0]);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (((r0[0] >> 16) | r0[1]) == 0) {
#else
    if (false) {
#endif
      line = uint64_t((first + 127) >> 8 & 0xFF) * 0x0101010101010101ull;
    } else {
      uint32_t s[8], d[8];
      s[0] = first;
      for (int k = 1; k < 8; ++k) s[k] = Sra(Be16s(coefs + 2 * k) * Be32(quant + 4 * k), 11);
      Turn(s, d);
      uint8_t b[8];
      for (int k = 0; k < 8; ++k) b[k] = uint8_t((d[k] + 127) >> 8);
      std::memcpy(&line, b, 8);
    }
    const B16 two = B16(D2{line, line});
    for (int i = 0; i < 8; i += 2) Write(mode, dst, stride, src, src_stride, i, two);
    return;
  }
  U4 left[8], right[8];  // columns 0 to 3 and 4 to 7, a row each
  {
    U4 s[8], t[8];
    for (int i = 0; i < 8; ++i) {
      const D2 c = D2(Swap2(row[i]));
      const uint64_t lo = c[0], hi = c[1];
      s[i] = Sra(U4(__builtin_convertvector(Load<H4>(&lo), S4)) * U4(Swap4(Load<B16>(quant + 32 * i))), 11);
      t[i] = Sra(U4(__builtin_convertvector(Load<H4>(&hi), S4)) * U4(Swap4(Load<B16>(quant + 32 * i + 16))), 11);
    }
    Turn(s, left);
    Turn(t, right);
  }
  const U4 round = {127, 127, 127, 127};
  H8 column[8];
  {
    U4 s[8], upper[8], lower[8];
    Across(left, s);
    Across(right, s + 4);
    Turn(s, upper);
    Across(left + 4, s);
    Across(right + 4, s + 4);
    Turn(s, lower);
    for (int k = 0; k < 8; ++k)  // the low halves
      column[k] = __builtin_shufflevector(H8(upper[k] + round), H8(lower[k] + round), 0, 2, 4, 6, 8, 10, 12, 14);
  }
  B16 x[4];  // bits 8 to 15: columns 2j and 2j + 1
  for (int j = 0; j < 4; ++j)
    x[j] = __builtin_shufflevector(B16(column[2 * j]), B16(column[2 * j + 1]), 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21,
                                   23, 25, 27, 29, 31);
  const B16 y0 = Low(x[0], x[2]), y1 = High(x[0], x[2]), y2 = Low(x[1], x[3]), y3 = High(x[1], x[3]);
  const B16 z0 = Low(y0, y2), z1 = High(y0, y2), z2 = Low(y1, y3), z3 = High(y1, y3);
  Write(mode, dst, stride, src, src_stride, 0, Low(z0, z2));
  Write(mode, dst, stride, src, src_stride, 2, High(z0, z2));
  Write(mode, dst, stride, src, src_stride, 4, Low(z1, z3));
  Write(mode, dst, stride, src, src_stride, 6, High(z1, z3));
}

// Where the n-th coefficient of the stream's order goes (what the copy at the end of the original does).
constexpr uint8_t kPlace[64] = {0,  1,  8,  9,  2,  3,  10, 11, 4,  5,  12, 13, 6,  7,  14, 15, 20, 21, 28, 29, 22, 23,
                                30, 31, 16, 17, 24, 25, 32, 33, 40, 41, 34, 35, 42, 43, 48, 49, 56, 57, 50, 51, 58, 59,
                                18, 19, 26, 27, 36, 37, 44, 45, 38, 39, 46, 47, 52, 53, 60, 61, 54, 55, 62, 63};

}  // namespace

void BlockPixels(int mode, uint8_t* dst, int64_t stride, const uint8_t* coefs, const uint8_t* quant, const uint8_t* src,
                 int64_t src_stride) {
  if (mode == kPut)
    Pixels<kPut>(dst, stride, coefs, quant, nullptr, 0);
  else if (mode == kAdd)
    Pixels<kAdd>(dst, stride, coefs, quant, src, src_stride);
  else
    Pixels<kTwice>(dst, stride, coefs, quant, nullptr, 0);
}

bool ReadCoefs(uint8_t* out, uint32_t* word, uint32_t* count, const uint8_t** at) {
  uint64_t bits = *word;
  uint32_t left = *count;
  const uint8_t* p = *at;
  if (left > 32 || (bits >> left) != 0) return false;
  // A word is loaded when a read wants more bits than are left, as the original does.
  const auto need = [&](uint32_t n) __attribute__((always_inline)) {
    if (left < n) {
      bits |= uint64_t(Be32(p)) << left;
      p += 4;
      left += 32;
    }
  };
  const auto one = [&]() __attribute__((always_inline)) {
    need(1);
    const uint32_t v = uint32_t(bits) & 1;
    bits >>= 1;
    --left;
    return v;
  };
  const auto put = [&](uint32_t n, uint32_t v) __attribute__((always_inline)) {
    const uint16_t be = __builtin_bswap16(uint16_t(v));
    std::memcpy(out + 2 * size_t(kPlace[n & 63]), &be, 2);
  };
  uint16_t first;
  std::memcpy(&first, out, 2);
  std::memset(out, 0, 128);
  std::memcpy(out, &first, 2);

  need(4);
  const uint32_t planes = uint32_t(bits) & 15;
  bits >>= 4;
  left -= 4;
  // The open groups: n << 2 | kind, 0 one that is done. Kind 0: four at n, then 1; 1: opens three groups of kind 2 and
  // is one; 2: four at n; 3: one coefficient. At most 63 single ones go below the start and 9 groups after the six.
  uint8_t list[96];
  uint32_t begin = 72, end = 78;
  static constexpr uint8_t kStart[6] = {4 << 2, 24 << 2, 44 << 2, 1 << 2 | 3, 2 << 2 | 3, 3 << 2 | 3};
  std::memcpy(list + begin, kStart, 6);
  for (uint32_t size = planes; size > 1; --size) {  // size: a value's bits, its sign the uppermost
    const uint32_t top = 1u << (size - 1), low = top - 1;
    const auto value = [&]() __attribute__((always_inline)) {
      need(size);
      const uint32_t v = uint32_t(bits);
      bits >>= size;
      left -= size;
      const uint32_t magnitude = (v & low) | top, negative = 0u - (v >> (size - 1) & 1);
      return (magnitude ^ negative) - negative;
    };
    for (uint32_t i = begin; i < end;) {
      const uint32_t e = list[i];
      if (e == 0 || one() == 0) {
        ++i;
        continue;
      }
      const uint32_t n = e >> 2, kind = e & 3;
      if (kind == 3) {
        list[i++] = 0;
        put(n, value());
        continue;
      }
      if (kind == 1) {
        list[i] = uint8_t(n << 2 | 2);
        list[end] = uint8_t((n + 4) << 2 | 2);
        list[end + 1] = uint8_t((n + 8) << 2 | 2);
        list[end + 2] = uint8_t((n + 12) << 2 | 2);
        end += 3;
        continue;
      }
      if (kind == 0)
        list[i] = uint8_t((n + 4) << 2 | 1);
      else
        list[i++] = 0;
      for (uint32_t k = n; k < n + 4; ++k) {
        if (one() != 0)
          list[--begin] = uint8_t(k << 2 | 3);
        else
          put(k, value());
      }
    }
  }
  if (planes != 0) {  // the last plane: one or minus one
    const auto value = [&]() __attribute__((always_inline)) { return (0u - one()) | 1u; };
    for (uint32_t i = begin; i < end;) {
      const uint32_t e = list[i];
      if (e == 0 || one() == 0) {
        ++i;
        continue;
      }
      const uint32_t n = e >> 2, kind = e & 3;
      if (kind == 3) {
        ++i;
        put(n, value());
        continue;
      }
      if (kind == 1) {
        list[i] = uint8_t(n << 2 | 2);
        list[end] = uint8_t((n + 4) << 2 | 2);
        list[end + 1] = uint8_t((n + 8) << 2 | 2);
        list[end + 2] = uint8_t((n + 12) << 2 | 2);
        end += 3;
        continue;
      }
      if (kind == 0)
        list[i] = uint8_t((n + 4) << 2 | 1);
      else
        ++i;
      for (uint32_t k = n; k < n + 4; ++k)
        if (one() == 0) put(k, value());
    }
  }
  *word = uint32_t(bits);
  *count = left;
  *at = p;
  return true;
}

#if !defined(MP3_BINK_TEST)
namespace {

enum Why : int { kTaken = 0, kRange, kLines, kOver, kWord, kWhys };
constexpr const char* kWhat[kWhys] = {"taken", "a range across 0xE0000000 or the end", "the lines' distance",
                                      "two ranges over each other", "the reader's word"};
std::atomic<bool> g_noted[2][kWhys];
std::atomic<uint64_t> g_declined[2][kWhys];
std::atomic<uint64_t> g_compared[2], g_differ[2];
std::atomic<int> g_lines;
std::atomic<int64_t> g_last_ms;

// The verify mode's record of the call that the original is running.
struct Check {
  uint8_t want[256];
  uint32_t words[3];
};
thread_local Check g_check;

bool On() {
  static const bool on = REXCVAR_GET(mpayne3_bink);
  const int off = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed);
  return on && off != 987;
}
bool VerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_bink_verify);
  return on;
}

[[gnu::cold, gnu::noinline]] void Note(int what, int why) {
  if (g_noted[what][why].exchange(true)) return;
  const char* who = what ? "the coefficient reader" : "the transform";
  if (why == kTaken)
    REXLOG_INFO("[mpayne3_bink] {}: the first call taken (the patched copy of the plane decoder runs{})", who,
                VerifyOn() ? ", with mpayne3_bink_verify: the original runs, compared" : "");
  else
    REXLOG_INFO("[mpayne3_bink] {}: a call declined, {}; the original ran (logged once per reason)", who, kWhat[why]);
}

bool Decline(int what, int why) {
  g_declined[what][why].fetch_add(1, std::memory_order_relaxed);
  if (!g_noted[what][why].load(std::memory_order_relaxed)) Note(what, why);
  return false;
}

// [ea, ea + bytes) on one side of 0xE0000000 and inside the address space.
bool Straight(uint32_t ea, uint64_t bytes) {
  const uint64_t end = uint64_t(ea) + bytes;
  return ea < 0xE0000000u ? end <= 0xE0000000u : end <= 0x100000000ull;
}
bool Apart(uint32_t a, uint64_t a_bytes, uint32_t b, uint64_t b_bytes) {
  return uint64_t(a) + a_bytes <= b || uint64_t(b) + b_bytes <= a;
}

[[gnu::cold, gnu::noinline]] void Count(int what, bool same) {
  g_compared[what].fetch_add(1, std::memory_order_relaxed);
  if (!same) g_differ[what].fetch_add(1, std::memory_order_relaxed);
  const int64_t now =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t last = g_last_ms.load(std::memory_order_relaxed);
  if (last == 0) {
    g_last_ms.compare_exchange_strong(last, now);
  } else if (now - last >= 60000 && g_last_ms.compare_exchange_strong(last, now)) {
    uint64_t declined[2] = {};
    for (int w = 0; w < 2; ++w)
      for (int y = 1; y < kWhys; ++y) declined[w] += g_declined[w][y].load();
    REXLOG_INFO("[mpayne3_bink] verify: {} blocks compared, {} differ, {} declined; {} coefficient lists compared, {} "
                "differ, {} declined",
                g_compared[0].load(), g_differ[0].load(), declined[0], g_compared[1].load(), g_differ[1].load(),
                declined[1]);
  }
}

}  // namespace

bool AheadOn() {
  static const bool on = REXCVAR_GET(mpayne3_bink_prefetch);
  const int off = banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed);
  return on && off != 987 && off != 980;
}

bool Block(const Memory& m, int mode, uint32_t dst, uint32_t stride, uint32_t coefs, uint32_t quant, uint32_t src,
           uint32_t src_stride, bool* check) {
  if (!On()) return false;
  const uint32_t wide = mode == kTwice ? 16 : 8;
  if (stride - wide > kMaxStride - wide || (mode == kAdd && src_stride > kMaxStride)) return Decline(0, kLines);
  const uint64_t bytes = uint64_t(wide - 1) * stride + wide;
  if (!Straight(dst, bytes) || !Straight(coefs, 128) || !Straight(quant, 256)) return Decline(0, kRange);
  if (!Apart(dst, bytes, coefs, 128) || !Apart(dst, bytes, quant, 256)) return Decline(0, kOver);
  const uint8_t* from = nullptr;
  if (mode == kAdd) {
    const uint64_t src_bytes = 7ull * src_stride + 8;
    if (!Straight(src, src_bytes)) return Decline(0, kRange);
    if (!Apart(dst, bytes, src, src_bytes)) return Decline(0, kOver);
    from = m.At(src);
  }
  if (!g_noted[0][kTaken].load(std::memory_order_relaxed)) [[unlikely]] Note(0, kTaken);
  if (VerifyOn()) [[unlikely]] {
    BlockPixels(mode, g_check.want, 16, m.At(coefs), m.At(quant), from, src_stride);
    *check = true;
    return false;
  }
  if (mode == kPut)
    Pixels<kPut>(m.At(dst), stride, m.At(coefs), m.At(quant), nullptr, 0);
  else if (mode == kAdd)
    Pixels<kAdd>(m.At(dst), stride, m.At(coefs), m.At(quant), from, src_stride);
  else
    Pixels<kTwice>(m.At(dst), stride, m.At(coefs), m.At(quant), nullptr, 0);
  return true;
}

[[gnu::cold, gnu::noinline]] void BlockCheck(const Memory& m, int mode, uint32_t dst, uint32_t stride) {
  const uint32_t wide = mode == kTwice ? 16 : 8;
  bool same = true;
  for (uint32_t i = 0; i < wide && same; ++i) {
    const uint8_t* got = m.At(dst) + uint64_t(i) * stride;
    if (std::memcmp(got, g_check.want + 16 * i, wide) == 0) continue;
    same = false;
    if (g_lines.fetch_add(1) < 20) {
      uint64_t a, b;
      std::memcpy(&a, got, 8);
      std::memcpy(&b, g_check.want + 16 * i, 8);
      REXLOG_WARN("[mpayne3_bink] verify: a block (mode {}) at {:08X} differs in line {}: the original gives {:016X}, "
                  "this {:016X}", mode, dst, i, __builtin_bswap64(a), __builtin_bswap64(b));
    }
  }
  Count(0, same);
}

bool Coefs(const Memory& m, uint32_t out, uint32_t reader, bool* check) {
  if (!On()) return false;
  if (!Straight(out, 128) || !Straight(reader, 12)) return Decline(1, kRange);
  if (!Apart(out, 128, reader, 12)) return Decline(1, kOver);
  uint8_t* state = m.At(reader);
  uint32_t word = Be32(state), left = Be32(state + 8);
  const uint32_t at = Be32(state + 4);
  // At most 4 bits, 15 planes of fewer than 100 flags and 63 values of up to 16 bits: less than 1 KB.
  if (!Straight(at, 1024)) return Decline(1, kRange);
  const uint8_t* const from = m.At(at);
  const uint8_t* p = from;
  if (VerifyOn()) [[unlikely]] {
    std::memcpy(g_check.want, m.At(out), 128);
    if (!ReadCoefs(g_check.want, &word, &left, &p)) return Decline(1, kWord);
    if (!g_noted[1][kTaken].load(std::memory_order_relaxed)) Note(1, kTaken);
    g_check.words[0] = word;
    g_check.words[1] = at + uint32_t(p - from);
    g_check.words[2] = left;
    *check = true;
    return false;
  }
  if (!Apart(out, 128, at, 1024)) return Decline(1, kOver);
  if (!ReadCoefs(m.At(out), &word, &left, &p)) return Decline(1, kWord);
  if (!g_noted[1][kTaken].load(std::memory_order_relaxed)) [[unlikely]] Note(1, kTaken);
  const uint32_t be[3] = {__builtin_bswap32(word), __builtin_bswap32(at + uint32_t(p - from)), __builtin_bswap32(left)};
  std::memcpy(state, be, 12);
  return true;
}

[[gnu::cold, gnu::noinline]] void CoefsCheck(const Memory& m, uint32_t out, uint32_t reader) {
  const uint8_t* state = m.At(reader);
  const uint32_t words[3] = {Be32(state), Be32(state + 4), Be32(state + 8)};
  const bool block = std::memcmp(m.At(out), g_check.want, 128) == 0;
  const bool same = block && std::memcmp(words, g_check.words, 12) == 0;
  if (!same && g_lines.fetch_add(1) < 20)
    REXLOG_WARN("[mpayne3_bink] verify: a coefficient list differs ({}): the original leaves the reader at {:08X} "
                "{:08X} {}, this at {:08X} {:08X} {}", block ? "the block is the same" : "the block too", words[0],
                words[1], words[2], g_check.words[0], g_check.words[1], g_check.words[2]);
  Count(1, same);
}
#endif  // MP3_BINK_TEST

}  // namespace mpayne3::bink
