// MPayne3-nx (2026-12-15): the triangles of a mesh bound near a point (app/src/cpu/hot/mp3_bound_natives.h has the
// description and what is declined; tools/mp3_patch_bound.py puts the calls in).
#include "cpu/hot/mp3_bound_natives.h"

#include <cstdint>
#include <cstring>

#if defined(__aarch64__)
#include <arm_neon.h>
#else
#include <immintrin.h>
#endif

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

REXCVAR_DEFINE_BOOL(mpayne3_bound, true, "MPayne3",
                    "The triangles of a mesh bound near a point (the fire): the box tree's walk and the loop that copies "
                    "the triangles, in vectors (exact: app/src/cpu/hot/mp3_bound_natives.h). In-run A/B 973 turns it off "
                    "in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_bound_verify, false, "MPayne3",
                    "mpayne3_bound: make each result in a buffer, let the original run and compare (the first mismatches "
                    "and a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::bound {
namespace {

// Vectors in the guest's order: its element 0 in lane 0.
#if defined(__aarch64__)
using F4 = float32x4_t;
using H8 = int16x8_t;
#define MP3_INLINE [[gnu::always_inline]] inline
MP3_INLINE F4 LoadF(const void* p) {
  return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(static_cast<const uint8_t*>(p))));
}
MP3_INLINE void StoreF(void* p, F4 v) {
  vst1q_u8(static_cast<uint8_t*>(p), vrev32q_u8(vreinterpretq_u8_f32(v)));
}
MP3_INLINE F4 LoadReg(const float* f) {  // a register of the context: the guest's element 0 in lane 3
  const F4 v = vrev64q_f32(vld1q_f32(f));
  return vextq_f32(v, v, 2);
}
MP3_INLINE H8 LoadH(const void* p) {
  return vreinterpretq_s16_u8(vrev16q_u8(vld1q_u8(static_cast<const uint8_t*>(p))));
}
MP3_INLINE F4 LoadInts(const void* p) {  // four int16 to floats
  return vcvtq_f32_s32(vmovl_s16(vreinterpret_s16_u8(vrev16_u8(vld1_u8(static_cast<const uint8_t*>(p))))));
}
MP3_INLINE bool Beyond(H8 n, H8 lo, H8 hi) {  // any lane outside [lo, hi]
  const uint16x8_t out = vorrq_u16(vcgtq_s16(n, hi), vcgtq_s16(lo, n));
  return vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(out, 8)), 0) != 0;
}
MP3_INLINE F4 Add(F4 a, F4 b) { return vaddq_f32(a, b); }
MP3_INLINE F4 Sub(F4 a, F4 b) { return vsubq_f32(a, b); }
MP3_INLINE F4 Mul(F4 a, F4 b) { return vmulq_f32(a, b); }
MP3_INLINE F4 Min(F4 a, F4 b) { return vminq_f32(a, b); }
MP3_INLINE F4 Max(F4 a, F4 b) { return vmaxq_f32(a, b); }
MP3_INLINE F4 And(F4 a, F4 b) {
  return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(a), vreinterpretq_u32_f32(b)));
}
MP3_INLINE F4 Or(F4 a, F4 b) {
  return vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(a), vreinterpretq_u32_f32(b)));
}
MP3_INLINE F4 Pairs(F4 a, F4 b) { return vpaddq_f32(a, b); }  // a0 + a1, a2 + a3, b0 + b1, b2 + b3
MP3_INLINE F4 WithW(F4 a, F4 b) { return vcopyq_laneq_f32(a, 3, b, 0); }  // a's lane 3 becomes b's lane 0
MP3_INLINE F4 Splat(float f) { return vdupq_n_f32(f); }
MP3_INLINE F4 Yzx(F4 a) {  // 1, 2, 0, 3
  const F4 t = vextq_f32(a, a, 1);  // 1, 2, 3, 0
  return vcopyq_laneq_f32(vcopyq_laneq_f32(t, 2, a, 0), 3, a, 3);
}
// Every one of the three lanes: hi > least and most > lo.
MP3_INLINE bool Holds(F4 hi, F4 least, F4 most, F4 lo) {
  const uint32x4_t t = vandq_u32(vcgtq_f32(hi, least), vcgtq_f32(most, lo));
  return (vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(t)), 0) & 0xFFFFFFFFFFFFull) == 0xFFFFFFFFFFFFull;
}
// The port's own forms of vmaddfp, vnmsubfp and vrefp (tools/vmx_float_macros.py).
#if defined(REX_VMX_FUSED_MADD)
MP3_INLINE F4 Fma(F4 a, F4 b, F4 c) { return vfmaq_f32(c, a, b); }
MP3_INLINE F4 Nms(F4 a, F4 b, F4 c) { return vnegq_f32(vfmaq_f32(vnegq_f32(c), a, b)); }
#else
#error "mpayne3_bound.cpp: the unfused vmaddfp on arm64 is not written here"
#endif
MP3_INLINE F4 Ref(F4 x) {
#if defined(REX_VMX_FAST_ESTIMATES)
  F4 e = vrecpeq_f32(x);
  e = vmulq_f32(e, vrecpsq_f32(x, e));
#if !defined(REX_VMX_ESTIMATE_ONE_STEP)
  e = vmulq_f32(e, vrecpsq_f32(x, e));
#endif
  return e;
#else
  return vdivq_f32(vdupq_n_f32(1.0f), x);
#endif
}
#else
using F4 = __m128;
using H8 = __m128i;
#define MP3_INLINE [[gnu::always_inline]] inline
MP3_INLINE __m128i Bytes(const void* p) { return _mm_loadu_si128(static_cast<const __m128i*>(p)); }
MP3_INLINE __m128i Rev32(__m128i v) {
  return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}
MP3_INLINE __m128i Rev16(__m128i v) {
  return _mm_shuffle_epi8(v, _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14));
}
MP3_INLINE F4 LoadF(const void* p) { return _mm_castsi128_ps(Rev32(Bytes(p))); }
MP3_INLINE void StoreF(void* p, F4 v) { _mm_storeu_si128(static_cast<__m128i*>(p), Rev32(_mm_castps_si128(v))); }
MP3_INLINE F4 LoadReg(const float* f) {
  const F4 v = _mm_loadu_ps(f);
  return _mm_shuffle_ps(v, v, 0x1B);
}
MP3_INLINE H8 LoadH(const void* p) { return Rev16(Bytes(p)); }
MP3_INLINE F4 LoadInts(const void* p) {
  return _mm_cvtepi32_ps(_mm_cvtepi16_epi32(Rev16(_mm_loadl_epi64(static_cast<const __m128i*>(p)))));
}
MP3_INLINE bool Beyond(H8 n, H8 lo, H8 hi) {
  return _mm_movemask_epi8(_mm_or_si128(_mm_cmpgt_epi16(n, hi), _mm_cmpgt_epi16(lo, n))) != 0;
}
MP3_INLINE F4 Add(F4 a, F4 b) { return _mm_add_ps(a, b); }
MP3_INLINE F4 Sub(F4 a, F4 b) { return _mm_sub_ps(a, b); }
MP3_INLINE F4 Mul(F4 a, F4 b) { return _mm_mul_ps(a, b); }
MP3_INLINE F4 Min(F4 a, F4 b) { return _mm_min_ps(a, b); }
MP3_INLINE F4 Max(F4 a, F4 b) { return _mm_max_ps(a, b); }
MP3_INLINE F4 And(F4 a, F4 b) { return _mm_and_ps(a, b); }
MP3_INLINE F4 Or(F4 a, F4 b) { return _mm_or_ps(a, b); }
MP3_INLINE F4 Pairs(F4 a, F4 b) { return _mm_hadd_ps(a, b); }
MP3_INLINE F4 WithW(F4 a, F4 b) { return _mm_insert_ps(a, b, 0x30); }
MP3_INLINE F4 Splat(float f) { return _mm_set1_ps(f); }
MP3_INLINE F4 Yzx(F4 a) { return _mm_shuffle_ps(a, a, _MM_SHUFFLE(3, 0, 2, 1)); }
MP3_INLINE bool Holds(F4 hi, F4 least, F4 most, F4 lo) {
  return (_mm_movemask_ps(_mm_and_ps(_mm_cmpgt_ps(hi, least), _mm_cmpgt_ps(most, lo))) & 7) == 7;
}
MP3_INLINE F4 Fma(F4 a, F4 b, F4 c) { return _mm_add_ps(_mm_mul_ps(a, b), c); }
MP3_INLINE F4 Nms(F4 a, F4 b, F4 c) { return _mm_xor_ps(_mm_sub_ps(_mm_mul_ps(a, b), c), _mm_set1_ps(-0.0f)); }
MP3_INLINE F4 Ref(F4 x) { return _mm_div_ps(_mm_set1_ps(1.0f), x); }
#endif

MP3_INLINE uint32_t U32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
MP3_INLINE uint32_t U16(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return __builtin_bswap16(v);
}
MP3_INLINE void PutU16(uint8_t* p, uint32_t v) {
  const uint16_t b = __builtin_bswap16(uint16_t(v));
  std::memcpy(p, &b, 2);
}
MP3_INLINE void PutU32(uint8_t* p, uint32_t v) {
  const uint32_t b = __builtin_bswap32(v);
  std::memcpy(p, &b, 4);
}

// [ea, ea + size) lies on one side of 0xE0000000 and inside the address space.
MP3_INLINE bool OneSide(uint32_t ea, uint32_t size) {
  const uint64_t end = uint64_t(ea) + size;
  return end <= 0x100000000ull && !(ea < 0xE0000000u && end > 0xE0000000ull);
}

// The game's lane masks (made at its start): the three lanes, and the 1.0 that goes into the fourth.
constexpr uint32_t kLanes = 0x837D33C0u, kFourth = 0x837D33A0u, kSeed = 0x837D3350u;

// Up to 65535 + 254 polygons of 16 bytes; the corners: 65536 of 6 bytes, read 8 at a time.
constexpr uint32_t kPolygonBytes = 0x110000u, kCornerBytes = 6u * 65536u + 2u;

MP3_INLINE F4 Corner(const uint8_t* corners, const uint8_t* index, F4 scale, F4 offset) {
  return Fma(LoadInts(corners + 6 * uint64_t(U16(index))), scale, offset);
}

bool Finite(const uint8_t* p) {  // three floats
  for (int i = 0; i < 3; ++i)
    if ((U32(p + 4 * i) & 0x7F800000u) == 0x7F800000u) return false;
  return true;
}

}  // namespace

int32_t WalkRun(const Memory& m, uint32_t tree, uint32_t query, uint8_t* list, int32_t room, uint32_t* r3) {
  if (!OneSide(tree, 112) || !OneSide(query, 60)) return -1;
  const uint8_t* const t = m.At(tree);
  const uint8_t* const q = m.At(query);
  const uint32_t subtrees = U16(t + 102);
  if (subtrees == 0) return -1;  // (nothing to do: the original is as quick)
  const uint32_t nodes_ea = U32(t), sub_ea = U32(t + 96), bound = U32(q + 4);
  if (!OneSide(nodes_ea, 16u * 65536u) || !OneSide(sub_ea, 16 * subtrees) || !OneSide(bound, 176)) return -1;
  const uint8_t* const b = m.At(bound);
  const uint8_t* const scale_at = m.At((bound + 128) & ~0xFu);
  const uint8_t* const offset_at = m.At((bound + 144) & ~0xFu);
  const uint32_t polygons_ea = U32(b + 124), corners_ea = U32(b + 160);
  const uint8_t* const lanes = m.At(kLanes);
  const uint8_t* const seed = m.At(kSeed);
  if (!OneSide(polygons_ea, kPolygonBytes) || !OneSide(corners_ea, kCornerBytes) || !Finite(scale_at) ||
      !Finite(offset_at) || (U32(lanes) & U32(lanes + 4) & U32(lanes + 8)) != 0xFFFFFFFFu || U32(lanes + 12) != 0 ||
      (U32(seed) | U32(seed + 4) | U32(seed + 8)) != 0)
    return -1;
  const uint8_t* const nodes = m.At(nodes_ea);
  const uint8_t* const polygons = m.At(polygons_ea);
  const uint8_t* const corners = m.At(corners_ea);
  const F4 scale = LoadF(scale_at), offset = LoadF(offset_at);
  const F4 least = LoadF(m.At((query + 16) & ~0xFu)), most = LoadF(m.At((query + 32) & ~0xFu));
  // A box's six numbers against the query's: least <= the query's greatest, greatest >= the query's least.
  alignas(16) uint8_t lo_bytes[16], hi_bytes[16];
  for (int i = 0; i < 8; ++i) {
    PutU16(lo_bytes + 2 * i, 0x8000u);
    PutU16(hi_bytes + 2 * i, 0x7FFFu);
  }
  std::memcpy(lo_bytes + 6, q + 48, 6);
  std::memcpy(hi_bytes, q + 54, 6);
  const H8 lo = LoadH(lo_bytes), hi = LoadH(hi_bytes);

  int32_t found = 0;
  uint32_t last = 0;
  const uint8_t* sub = m.At(sub_ea);
  for (uint32_t s = 0; s < subtrees; ++s, sub += 16) {
    last = !Beyond(LoadH(sub), lo, hi);
    if (!last) continue;
    int32_t i = int32_t(U16(sub + 12));
    const int32_t end = int32_t(U16(sub + 14));
    while (i < end) {
      const uint8_t* const p = nodes + 16 * int64_t(i);
      const uint32_t tail = U32(p + 12);
      const uint32_t n = tail >> 8 & 0xFF;  // a leaf's polygons
      if (Beyond(LoadH(p), lo, hi)) {
        last = 0;
        i += n ? 1 : int32_t(tail >> 16);
        continue;
      }
      last = 1;
      ++i;
      for (uint32_t k = 0; k < n; ++k) {
        const uint32_t number = (tail >> 16) + k;
        const uint8_t* const g = polygons + 16 * uint64_t(number);
        if ((g[3] & 3) == 0) {
          const F4 c0 = Corner(corners, g + 4, scale, offset);
          const F4 c1 = Corner(corners, g + 6, scale, offset);
          const F4 c2 = Corner(corners, g + 8, scale, offset);
          if (!Holds(most, Min(Min(c0, c1), c2), Max(Max(c0, c1), c2), least)) continue;
        }
        if (found < room) PutU16(list + 2 * int64_t(found++), number);
      }
    }
  }
  *r3 = last;
  return found;
}

bool CopyRun(const Memory& m, const Triangles& t, int32_t n, uint8_t* first) {
  if (!OneSide(t.bound, 176) || !OneSide(t.list, 2u * 0x20000u)) return false;
  const uint8_t* const b = m.At(t.bound);
  const uint32_t polygons_ea = U32(b + 124), corners_ea = U32(b + 160);
  if (!OneSide(polygons_ea, kPolygonBytes) || !OneSide(corners_ea, kCornerBytes)) return false;
  const uint8_t* const polygons = m.At(polygons_ea);
  const uint8_t* const corners = m.At(corners_ea);
  const uint8_t* const list = m.At(t.list) + 2 * uint64_t(t.start);
  const int32_t numbers = int32_t(U32(b + 168));
  const F4 scale = LoadF(m.At((t.bound + 128) & ~0xFu)), offset = LoadF(m.At((t.bound + 144) & ~0xFu));
  const F4 lanes = LoadF(m.At(kLanes)), fourth = LoadF(m.At(kFourth));
  const F4 none = LoadF(m.At(t.normal & ~0xFu));
  // v63 = x0 z0 x1 z1 and v62 = y0 w0 y1 w1 of the matrix's rows 0 to 3 (named by the vmrghw that made them): their
  // merges are the columns the corners are multiplied with; v60 is the third column.
  const F4 a = LoadReg(t.x), c = LoadReg(t.y), z = LoadReg(t.z);
#if defined(__aarch64__)
  const F4 x = vzip1q_f32(a, c), y = vzip2q_f32(a, c);
#else
  const F4 x = _mm_unpacklo_ps(a, c), y = _mm_unpackhi_ps(a, c);
#endif
  const F4 one = Splat(1.0f);
  alignas(16) static constexpr uint32_t kXyz[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0};
  F4 xyz;
  std::memcpy(&xyz, kXyz, 16);
  for (int32_t i = n - 1; i >= 0; --i) {
    const uint32_t number = U16(list + 2 * int64_t(i));
    const uint8_t* const g = polygons + 16 * uint64_t(number);
    uint8_t* const r = first + 96 * int64_t(i);
    const F4 c0 = Corner(corners, g + 4, scale, offset);
    const F4 c1 = Corner(corners, g + 6, scale, offset);
    const F4 c2 = Corner(corners, g + 8, scale, offset);
    const F4 p0 = Or(fourth, And(c0, lanes)), p1 = Or(fourth, And(c1, lanes)), p2 = Or(fourth, And(c2, lanes));
    const F4 z0 = Mul(p0, z), z1 = Mul(p1, z), z2 = Mul(p2, z);
    StoreF(r, WithW(Pairs(Pairs(Mul(p0, x), Mul(p0, y)), Pairs(z0, z0)), p0));
    StoreF(r + 16, WithW(Pairs(Pairs(Mul(p1, x), Mul(p1, y)), Pairs(z1, z1)), p1));
    StoreF(r + 32, WithW(Pairs(Pairs(Mul(p2, x), Mul(p2, y)), Pairs(z2, z2)), p2));
    F4 normal = none;
    if (int32_t(number) < numbers) {
      uint32_t area_bits = U32(g);
      float area;
      std::memcpy(&area, &area_bits, 4);
      const F4 two = Add(Splat(area), Splat(area));
      const F4 e = Ref(two);
      const F4 inverse = Fma(e, Nms(e, two, one), e);
      const F4 u = Sub(c0, c1), v = Sub(c2, c1);
      const F4 u1 = Yzx(u), v1 = Yzx(v);
      const F4 u2 = Yzx(u1), v2 = Yzx(v1);  // 2, 0, 1, 3
      normal = Mul(Nms(v2, u1, Mul(v1, u2)), inverse);
    }
    const F4 ny = And(Mul(normal, y), xyz);
    StoreF(r + 64, Pairs(Pairs(And(Mul(normal, x), xyz), ny), Pairs(And(Mul(normal, z), xyz), ny)));
    PutU32(r + 80, 3);
    r[84] = 0;
    PutU32(r + 88, t.value);
  }
  return true;
}

namespace {

bool On() {
  static const bool on = REXCVAR_GET(mpayne3_bound);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 973;
}
bool VerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_bound_verify);
  return on;
}

enum : int { kWalks, kFound, kCopies, kCopied, kBeyond, kDeclined, kWalkBad, kCopyBad, kCounts };
std::atomic<uint64_t> g_count[kCounts];
std::atomic<int64_t> g_last_ms{0};

void Add(int what, uint64_t n) { g_count[what].fetch_add(n, std::memory_order_relaxed); }

// A line when the first call comes and every 60 s with calls after it.
void Report() {
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t last = g_last_ms.load(std::memory_order_relaxed);
  if (last != 0 && now - last < 60000) return;
  if (!g_last_ms.compare_exchange_strong(last, now)) return;
  const auto n = [](int what) { return g_count[what].load(std::memory_order_relaxed); };
  REXLOG_INFO("[mpayne3_bound] {} walks found {} polygons; {} copies of {} triangles, {} more were beyond the limit and "
              "not made; {} calls declined",
              n(kWalks), n(kFound), n(kCopies), n(kCopied), n(kBeyond), n(kDeclined));
  if (VerifyOn())
    REXLOG_INFO("[mpayne3_bound] verify: {} walks compared, {} differ; {} copies compared, {} differ", n(kWalks),
                n(kWalkBad), n(kCopies), n(kCopyBad));
}

constexpr int32_t kCheckRecords = 2048;
struct Checks {
  uint8_t list[2 * 65536];
  int32_t found = -1;
  uint32_t r3 = 0, at = 0, count_at = 0, before = 0;
  uint8_t records[96 * kCheckRecords];
  uint32_t from = 0;
  int32_t n = -1;
  uint32_t logged = 0;
};
Checks& Mine() {
  static thread_local Checks* const c = new Checks;
  return *c;
}

}  // namespace

bool Walk(uint8_t* base, uint8_t* high, uint32_t tree, uint32_t query, Walked* out) {
  const Memory m{base, high};
  out->check = false;
  if (!On()) return false;
  if (!OneSide(query, 60)) return false;
  // The results: the list's first number and the count of the depth the results are at.
  const uint32_t results = U32(m.At(query));
  if (!OneSide(results, 752)) return false;
  const uint8_t* const r = m.At(results);
  const uint32_t depth = U32(r + 748);
  if (depth > 255) return false;
  const uint32_t count_at = results + 2 * (depth + 53), start_at = results + 2 * (depth + 310);
  if (!OneSide(count_at, 2) || !OneSide(start_at, 2)) return false;
  const uint32_t count = U16(m.At(count_at)), list = U32(r + 100);
  const int32_t total = int32_t(U16(m.At(start_at)) + count), room = int32_t(U16(r + 104)) - total;
  const uint32_t at = list + 2 * uint32_t(total);
  if (room > 0 && !OneSide(at, 2 * uint32_t(room))) return false;
  const bool verify = VerifyOn();
  Checks* const c = verify ? &Mine() : nullptr;
  uint32_t r3 = 0;
  const int32_t found = WalkRun(m, tree, query, verify ? c->list : room > 0 ? m.At(at) : nullptr, room, &r3);
  if (found < 0) {
    Add(kDeclined, 1);
    return false;
  }
  Add(kWalks, 1);
  Add(kFound, uint64_t(found));
  Report();
  if (verify) {
    c->found = found;
    c->r3 = r3;
    c->at = at;
    c->count_at = count_at;
    c->before = count;
    out->check = true;
    return false;
  }
  if (found != 0) PutU16(m.At(count_at), count + uint32_t(found));
  out->r3 = r3;
  out->list = at;
  out->bytes = 2 * uint32_t(found);
  out->count = count_at;
  return true;
}

void WalkCheck(uint8_t* base, uint8_t* high, uint32_t query, uint32_t r3) {
  const Memory m{base, high};
  Checks& c = Mine();
  if (c.found < 0) return;
  const int32_t found = int32_t(U16(m.At(c.count_at))) - int32_t(c.before);
  const bool same = found == c.found && r3 == c.r3 &&
                    (found == 0 || std::memcmp(m.At(c.at), c.list, 2 * size_t(found)) == 0);
  if (!same) {
    Add(kWalkBad, 1);
    if (c.logged++ < 8)
      REXLOG_WARN("[mpayne3_bound] verify: a walk differs (query {:08X}): {} found, the original {}; r3 {} and {}", query,
                  c.found, found, c.r3, r3);
  }
  c.found = -1;
}

bool Copy(uint8_t* base, uint8_t* high, Triangles* t) {
  const Memory m{base, high};
  t->check = false;
  if (!On()) return false;
  const int32_t first = t->end - t->count;  // the first polygon's record
  const int32_t n = t->end <= t->limit ? t->count : t->limit - first;
  const uint32_t at = t->last - 64 - 96 * uint32_t(t->count - 1);
  t->from = t->to = at;
  const bool verify = VerifyOn();
  if (n > 0) {
    if (n > 65536 || !OneSide(at, 96 * uint32_t(n)) || (at & 0xF) != 0 || (verify && n > kCheckRecords)) {
      Add(kDeclined, 1);
      return false;
    }
    if (!CopyRun(m, *t, n, verify ? Mine().records : m.At(at))) {
      Add(kDeclined, 1);
      return false;
    }
    t->to = at + 96 * uint32_t(n);
    Add(kCopied, uint64_t(n));
  }
  Add(kCopies, 1);
  Add(kBeyond, uint64_t(t->count - (n > 0 ? n : 0)));
  if (verify) {
    Mine().from = at;
    Mine().n = n > 0 ? n : 0;
    t->check = true;
    return false;
  }
  return true;
}

void CopyCheck(uint8_t* base, uint8_t* high) {
  const Memory m{base, high};
  Checks& c = Mine();
  if (c.n < 0) return;
  bool same = true;
  for (int32_t i = 0; i < c.n && same; ++i) {
    const uint8_t* const g = m.At(c.from + 96 * uint32_t(i));
    const uint8_t* const r = c.records + 96 * size_t(i);
    if (std::memcmp(g, r, 48) == 0 && std::memcmp(g + 64, r + 64, 21) == 0 && std::memcmp(g + 88, r + 88, 4) == 0)
      continue;
    same = false;
    if (c.logged++ < 8) {
      int at = 0;
      while (at < 92 && (g[at] == r[at] || (at >= 48 && at < 64) || (at >= 85 && at < 88))) ++at;
      REXLOG_WARN("[mpayne3_bound] verify: a triangle differs (record {} of {}, from byte {}): {:08X}, the original "
                  "{:08X}", i, c.n, at & ~3, U32(r + (at & ~3)), U32(g + (at & ~3)));
    }
  }
  if (!same) Add(kCopyBad, 1);
  c.n = -1;
}

}  // namespace mpayne3::bound
