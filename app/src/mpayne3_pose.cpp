// MPayne3-nx (2026-12-15): the animation poses' inner loops, several bones at once (app/src/cpu/hot/mp3_pose_natives.h has
// the description and what is declined; tools/mp3_patch_pose.py puts the calls in).
#include "renut_pch.h"

#include "cpu/hot/mp3_anim_natives.h"
#include "cpu/hot/mp3_pose_natives.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#if defined(SSASR_NO_AB)
#include "renut_engine/gpu/ssasr_no_ab.h"
#else
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
}  // namespace banjo::renut_gpu
#endif

REXCVAR_DEFINE_BOOL(mpayne3_pose_natives, true, "MPayne3",
                    "The animation poses' inner loops, several bones at once: a clip's quaternion and vector tracks, the "
                    "quaternions from a skeleton's matrices and the matrices from a pose (exact: "
                    "app/src/cpu/hot/mp3_pose_natives.h). In-run A/B 971 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_pose_verify, false, "MPayne3",
                    "mpayne3_pose_natives: the originals run as well and the results are compared (the first mismatches "
                    "and a count every 60 s in the log). A check, slower; off by default")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mpayne3_pose_add, true, "MPayne3",
                    "A scaled pose put on top of another, four bones at once (exact: app/src/cpu/hot/mp3_pose_natives.h; "
                    "mpayne3_pose_verify checks it). In-run A/B 970 turns it off in the off half")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::pose {
namespace {

#define MP3_INLINE [[gnu::always_inline]] inline

// ---- vectors: four singles, the guest's element 0 in lane 0; the arithmetic by the generated code's own macros

using V = simde__m128;

#if defined(__aarch64__)
MP3_INLINE V Load(const uint8_t* p) {
  return simde__m128_from_neon_f32(vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))));
}
MP3_INLINE void Store(uint8_t* p, V v) {
  vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(simde__m128_to_neon_f32(v))));
}
MP3_INLINE V Sel(V mask, V yes, V no) {
  return simde__m128_from_neon_f32(vbslq_f32(vreinterpretq_u32_f32(simde__m128_to_neon_f32(mask)),
                                             simde__m128_to_neon_f32(yes), simde__m128_to_neon_f32(no)));
}
#else
MP3_INLINE simde__m128i Swap32(simde__m128i v) {
  return simde_mm_shuffle_epi8(v, simde_mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3));
}
MP3_INLINE V Load(const uint8_t* p) {
  return simde_mm_castsi128_ps(Swap32(simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(p))));
}
MP3_INLINE void Store(uint8_t* p, V v) {
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(p), Swap32(simde_mm_castps_si128(v)));
}
MP3_INLINE V Sel(V mask, V yes, V no) {
  return simde_mm_or_ps(simde_mm_and_ps(mask, yes), simde_mm_andnot_ps(mask, no));
}
#endif
MP3_INLINE V Splat(float f) { return simde_mm_set1_ps(f); }
MP3_INLINE V Add(V a, V b) { return simde_mm_add_ps(a, b); }
MP3_INLINE V Sub(V a, V b) { return simde_mm_sub_ps(a, b); }
MP3_INLINE V Mul(V a, V b) { return simde_mm_mul_ps(a, b); }
MP3_INLINE V Madd(V a, V b, V c) { return REX_VMADDFP(a, b, c); }  // a * b + c
MP3_INLINE V Nms(V a, V b, V c) { return REX_VNMSUBFP(a, b, c); }  // c - a * b
MP3_INLINE V More(V a, V b) { return simde_mm_cmpgt_ps(a, b); }
MP3_INLINE V Max0(V a) { return rex::ppc::VMaxFp(simde_mm_setzero_ps(), a); }
MP3_INLINE V Root(V a) { return REX_VRSQRTEFP(a); }
MP3_INLINE V Inverse(V a) { return REX_VREFP(a); }
MP3_INLINE V Or(V a, V b) { return simde_mm_or_ps(a, b); }
MP3_INLINE V And(V a, V b) { return simde_mm_and_ps(a, b); }

// N of them side by side (the same operations; the A57 has room for two chains at once).
template <int N>
struct W {
  V v[N];
};
#define MP3_WIDE1(name)                                \
  template <int N>                                     \
  MP3_INLINE W<N> name(W<N> a) {                       \
    for (int i = 0; i < N; ++i) a.v[i] = name(a.v[i]); \
    return a;                                          \
  }
#define MP3_WIDE2(name)                                        \
  template <int N>                                             \
  MP3_INLINE W<N> name(W<N> a, W<N> b) {                       \
    for (int i = 0; i < N; ++i) a.v[i] = name(a.v[i], b.v[i]); \
    return a;                                                  \
  }
#define MP3_WIDE3(name)                                                \
  template <int N>                                                     \
  MP3_INLINE W<N> name(W<N> a, W<N> b, W<N> c) {                       \
    for (int i = 0; i < N; ++i) a.v[i] = name(a.v[i], b.v[i], c.v[i]); \
    return a;                                                          \
  }
MP3_WIDE1(Max0)
MP3_WIDE1(Root)
MP3_WIDE1(Inverse)
MP3_WIDE2(Add)
MP3_WIDE2(Sub)
MP3_WIDE2(Mul)
MP3_WIDE2(Or)
MP3_WIDE2(And)
MP3_WIDE2(More)
MP3_WIDE3(Madd)
MP3_WIDE3(Nms)
MP3_WIDE3(Sel)
template <int N>
MP3_INLINE W<N> Wide(float f) {
  W<N> a;
  for (int i = 0; i < N; ++i) a.v[i] = Splat(f);
  return a;
}

// 1 / sqrt(a): the estimate and the game's own refinement of it.
template <int N>
MP3_INLINE W<N> Unit(W<N> a) {
  const W<N> e = Root(a);
  const W<N> f = Nms(a, Mul(e, e), Wide<N>(1.0f));
  return Madd(f, Mul(Wide<N>(0.5f), e), e);
}

// ---- keys, counts

bool On() {
  static const bool on = REXCVAR_GET(mpayne3_pose_natives);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 971;
}
bool VerifyOn() {
  static const bool on = REXCVAR_GET(mpayne3_pose_verify);
  return on;
}

enum What { kClips, kQuats, kVectors, kDeclined, kFrom, kTo, kQuatBad, kVectorBad, kFromBad, kToBad, kWhats };
std::atomic<uint64_t> g_count[kWhats];
std::atomic<int64_t> g_last_ms{0};
std::atomic<int> g_warned{0};
// The check's census: how often a channel has each kind (8: above 7), which number a quaternion leaves out, how full a
// batch is.
std::atomic<uint64_t> g_kinds[9], g_omits[5], g_batches[kBatch + 1];
std::atomic<uint64_t> g_added{0}, g_add_bad{0}, g_add_zeros{0};  // AddScaled's

void Report() {
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t last = g_last_ms.load(std::memory_order_relaxed);
  if (last != 0 && now - last < 60000) return;
  if (!g_last_ms.compare_exchange_strong(last, now)) return;
  const auto n = [](int what) { return g_count[what].load(std::memory_order_relaxed); };
  REXLOG_INFO("[mpayne3_pose] {} clips: {} quaternions, {} vectors, {} tracks declined; {} bones from matrices, {} to "
              "matrices; {} bones of scaled poses", n(kClips), n(kQuats), n(kVectors), n(kDeclined), n(kFrom), n(kTo),
              g_added.load(std::memory_order_relaxed));
  if (!VerifyOn()) return;
  REXLOG_INFO("[mpayne3_pose] verify: differ: {} quaternions, {} vectors, {} from matrices, {} to matrices, {} in scaled "
              "poses (and {} zeros of the other sign)", n(kQuatBad), n(kVectorBad), n(kFromBad), n(kToBad),
              g_add_bad.load(std::memory_order_relaxed), g_add_zeros.load(std::memory_order_relaxed));
  const auto c = [](const std::atomic<uint64_t>& v) { return v.load(std::memory_order_relaxed); };
  REXLOG_INFO("[mpayne3_pose] channels by kind 0..7: {} {} {} {} {} {} {} {}, above {}; left out none {}, x {}, y {}, z {}, "
              "w {}", c(g_kinds[0]), c(g_kinds[1]), c(g_kinds[2]), c(g_kinds[3]), c(g_kinds[4]), c(g_kinds[5]),
              c(g_kinds[6]), c(g_kinds[7]), c(g_kinds[8]), c(g_omits[0]), c(g_omits[1]), c(g_omits[2]), c(g_omits[3]),
              c(g_omits[4]));
  REXLOG_INFO("[mpayne3_pose] batches by tracks 1..8: {} {} {} {} {} {} {} {}", c(g_batches[1]), c(g_batches[2]),
              c(g_batches[3]), c(g_batches[4]), c(g_batches[5]), c(g_batches[6]), c(g_batches[7]), c(g_batches[8]));
}
MP3_INLINE void Count(int what, uint64_t n) { g_count[what].fetch_add(n, std::memory_order_relaxed); }
void ReportNow() {  // (the clock only every 1,024 calls)
  static std::atomic<uint32_t> calls{0};
  if ((calls.fetch_add(1, std::memory_order_relaxed) & 1023) == 0) Report();
}

// ---- reading a track's channels

MP3_INLINE uint32_t U32(const uint8_t* p) {
  uint32_t x;
  std::memcpy(&x, p, 4);
  return __builtin_bswap32(x);
}
MP3_INLINE uint32_t U16(const uint8_t* p) {
  uint16_t x;
  std::memcpy(&x, p, 2);
  return __builtin_bswap16(x);
}
MP3_INLINE float Single(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
MP3_INLINE const uint8_t* At(uint8_t* base, uint32_t ea) { return reinterpret_cast<const uint8_t*>(REX_RAW_ADDR(ea)); }

// The guest's words around a bit, the first one low.
MP3_INLINE uint64_t Words(const uint8_t* p, uint32_t bit) {
  uint64_t x;
  std::memcpy(&x, p + ((bit >> 5) << 2), 8);
#if defined(__aarch64__)
  __asm__("rev32 %0, %0" : "+r"(x));
  return x;
#else
  x = __builtin_bswap64(x);
  return (x << 32) | (x >> 32);
#endif
}
MP3_INLINE uint32_t Field(const uint8_t* p, uint32_t bit, uint32_t bits) {
  return uint32_t(Words(p, bit) >> (bit & 31)) & uint32_t((uint64_t(1) << bits) - 1);
}
// A scale or an offset with which number * scale + offset is the same with the host's denormals on and off: zero, or at
// least 2^-100 and finite (the exact sum is then a multiple of 2^-123, so it is 0 or a normal number).
MP3_INLINE bool Plain(uint32_t bits) { return ((bits >> 23) & 0xFF) - 27u < 228u || (bits << 1) == 0; }
MP3_INLINE float Scaled(float n, uint32_t scale, uint32_t offset) {
  return float(REX_FMADDS_KNOWN(double(n), double(Single(scale)), double(Single(offset))));
}

struct Two {
  float now, next;  // at the frame and at the next one
};

// One channel (at: its guest address). False: not one of those this reads.
MP3_INLINE bool Channel(uint8_t* base, uint32_t at, uint32_t kind, uint32_t frame, Two& v) {
  const uint8_t* const p = At(base, at);
  if (kind == 3) {  // numbers of a fixed length
    const uint32_t scale = U32(p), offset = U32(p + 4), bits = U16(p + 10);
    if (!Plain(scale) || !Plain(offset) || bits > 32) [[unlikely]]
      return false;
    const uint32_t bit = bits * frame, shift = bit & 31, mask = uint32_t((uint64_t(1) << bits) - 1);
    const uint64_t w = Words(p + 12, bit);
    const uint32_t a = uint32_t(w >> shift) & mask;
    const uint32_t b = shift + 2 * bits <= 64 ? uint32_t(w >> (shift + bits)) & mask : Field(p + 12, bit + bits, bits);
    v.now = Scaled(float(a), scale, offset);
    v.next = Scaled(float(b), scale, offset);
    return true;
  }
  if (kind == 1) {  // a constant
    v.now = v.next = Single(U32(p));
    return true;
  }
  if (kind == 7) {  // keys as differences of differences
    const uint32_t scale = U32(p), offset = U32(p + 4);
    anim::TrackOut out;
    if (!Plain(scale) || !Plain(offset) || !anim::TrackDecode(base, at, frame, out)) [[unlikely]]
      return false;
    v.now = Scaled(float(int32_t(out.prev)), scale, offset);
    v.next = Scaled(float(int32_t(out.next)), scale, offset);
    return true;
  }
  if (kind == 4) {  // indices into a table of numbers
    const uint32_t scale = U32(p), offset = U32(p + 4);
    const uint32_t index_bits = U16(p + 12), bits = U16(p + 14);
    if (!Plain(scale) || !Plain(offset) || bits > 32 || index_bits > 32) [[unlikely]]
      return false;
    const uint8_t* const values = p + ((U16(p + 8) + 4) << 2);
    const uint32_t a = Field(p + 16, index_bits * frame, index_bits);
    const uint32_t b = Field(p + 16, index_bits * frame + index_bits, index_bits);
    v.now = Scaled(float(Field(values, a * bits, bits)), scale, offset);
    v.next = Scaled(float(Field(values, b * bits, bits)), scale, offset);
    return true;
  }
  if (kind == 5) return false;
  v.now = Single(U32(p + ((frame + 1) << 2)));
  v.next = Single(U32(p + ((frame + 2) << 2)));
  return true;
}
MP3_INLINE uint32_t ChannelAt(uint32_t track, const uint8_t* h, int i) {
  return track + uint32_t(int32_t(int16_t(U16(h + 6 + 2 * i))) * 4);
}

MP3_INLINE void PutWord(uint8_t* base, uint32_t at, float f) {
  uint32_t x;
  std::memcpy(&x, &f, 4);
  REX_STORE_U32(at, x);
}

// ---- the quaternions' arithmetic

// The number that a unit quaternion leaves out.
template <int N>
MP3_INLINE W<N> LeftOut(W<N> a, W<N> b, W<N> c) {
  const W<N> d = Add(Mul(c, c), Add(Mul(b, b), Mul(a, a)));
  return Inverse(Root(Max0(Sub(Wide<N>(1.0f), d))));
}
template <int N>
struct Four {
  W<N> x, y, z, w;
};
template <int N>
MP3_INLINE W<N> Dot(const Four<N>& a, const Four<N>& b) {
  return Add(Add(Mul(a.w, b.w), Mul(a.z, b.z)), Add(Mul(a.y, b.y), Mul(a.x, b.x)));
}
template <int N>
MP3_INLINE W<N> Get(const float* f) {
  W<N> a;
  for (int i = 0; i < N; ++i) a.v[i] = simde_mm_loadu_ps(f + 4 * i);
  return a;
}

template <int N>
void Blend(const Quats* q, V out[kBatch], float left_out[kBatch]) {
  Four<N> a{Get<N>(q->now[0]), Get<N>(q->now[1]), Get<N>(q->now[2]), Get<N>(q->now[3])};
  Four<N> b{Get<N>(q->next[0]), Get<N>(q->next[1]), Get<N>(q->next[2]), Get<N>(q->next[3])};
  uint32_t any = 0;
  for (int i = 0; i < 4 * N; ++i) any |= q->omit[i];
  if (any != 0) {
    const W<N> ra = LeftOut(a.x, a.y, a.z), rb = LeftOut(b.x, b.y, b.z);
    for (int i = 0; i < N; ++i) simde_mm_storeu_ps(left_out + 4 * i, rb.v[i]);
    W<N> m1, m2, m3, m4;
    for (int i = 0; i < N; ++i) {
      const simde__m128i o = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(q->omit + 4 * i));
      const auto is = [&](int k) { return simde_mm_castsi128_ps(simde_mm_cmpeq_epi32(o, simde_mm_set1_epi32(k))); };
      m1.v[i] = is(1);
      m2.v[i] = is(2);
      m3.v[i] = is(3);
      m4.v[i] = is(4);
    }
    const W<N> m12 = Or(m1, m2), m123 = Or(m12, m3);
    const auto place = [&](Four<N>& f, W<N> r) {
      const Four<N> s = f;
      f.x = Sel(m1, r, s.x);
      f.y = Sel(m1, s.x, Sel(m2, r, s.y));
      f.z = Sel(m12, s.y, Sel(m3, r, s.z));
      f.w = Sel(m123, s.z, Sel(m4, r, s.w));
    };
    place(a, ra);
    place(b, rb);
  }
  const W<N> t = Get<N>(q->t), zero = Wide<N>(0.0f);
  const W<N> far = More(zero, Dot(b, a));  // the longer way: the first one's signs change
  const auto blend = [&](W<N> from, W<N> to) {
    const W<N> s = Sel(far, Sub(zero, from), from);
    return Madd(Sub(to, s), t, s);
  };
  const Four<N> v{blend(a.x, b.x), blend(a.y, b.y), blend(a.z, b.z), blend(a.w, b.w)};
  const W<N> u = Unit(Dot(v, v));
  const Four<N> r{Mul(v.x, u), Mul(v.y, u), Mul(v.z, u), Mul(v.w, u)};
  for (int i = 0; i < N; ++i) {
    V r0 = r.x.v[i], r1 = r.y.v[i], r2 = r.z.v[i], r3 = r.w.v[i];
    SIMDE_MM_TRANSPOSE4_PS(r0, r1, r2, r3);
    out[4 * i] = r0;
    out[4 * i + 1] = r1;
    out[4 * i + 2] = r2;
    out[4 * i + 3] = r3;
  }
}

constexpr uint32_t kFrame = 176;  // both track functions' stack frame
constexpr uint32_t kWordNow = 108, kWordNext = 124;

// The check: the originals' volatile registers are free here (the copy keeps its own in locals); r1 is put back.
void Run(PPCContext& ctx, uint8_t* base, Guest f, uint32_t r1, uint32_t track, uint32_t out, uint32_t frame, float t) {
  const uint64_t was = ctx.r1.u64;
  ctx.r1.u64 = r1;
  ctx.r3.u64 = track;
  ctx.r4.u64 = out;
  ctx.r5.u64 = frame;
  ctx.f1.f64 = double(t);
  f(ctx, base);
  ctx.r1.u64 = was;
}

void CheckQuats(PPCContext& ctx, uint8_t* base, Quats* q, uint32_t n) {
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t got[4], want[4];
    for (uint32_t k = 0; k < 4; ++k) got[k] = REX_LOAD_U32((q->out[i] & ~15u) + 4 * k);
    Run(ctx, base, q->quat, q->r1, q->track[i], q->out[i], q->frame[i], q->t[i]);
    for (uint32_t k = 0; k < 4; ++k) want[k] = REX_LOAD_U32((q->out[i] & ~15u) + 4 * k);
    const uint32_t now = REX_LOAD_U32(q->r1 - kFrame + kWordNow), next = REX_LOAD_U32(q->r1 - kFrame + kWordNext);
    const bool words = (q->omit[i] != 0 || now == q->words[i][0]) && next == q->words[i][1];
    if (std::memcmp(got, want, 16) == 0 && words) continue;
    Count(kQuatBad, 1);
    if (g_warned.fetch_add(1, std::memory_order_relaxed) < 24)
      REXLOG_WARN("[mpayne3_pose] verify: a quaternion differs (track {:08X} frame {} t {} left out {}, {} of {}): {:08X} "
                  "{:08X} {:08X} {:08X}, the original {:08X} {:08X} {:08X} {:08X}; words {:08X} {:08X}, the original {:08X} "
                  "{:08X}", q->track[i], q->frame[i], q->t[i], q->omit[i], i, n, got[0], got[1], got[2], got[3], want[0],
                  want[1], want[2], want[3], q->words[i][0], q->words[i][1], now, next);
  }
}

// ---- the loops over a list of bones

struct Page {  // the store cards, a page once
  uint32_t last = ~0u;
  MP3_INLINE void Mark([[maybe_unused]] uint8_t* base, uint32_t ea) {
    if ((ea >> 12) == last) return;
    last = ea >> 12;
    REX_CARD(ea);
  }
};

struct Change {
  uint32_t at, size;
  uint8_t was[16], now[16];
};
std::vector<Change>& Changes() {
  static thread_local std::vector<Change>* const v = new std::vector<Change>;
  return *v;
}

template <bool kCheck>
MP3_INLINE void Put(uint8_t* base, uint32_t ea, V v, Page& page) {
  uint8_t* const p = reinterpret_cast<uint8_t*>(REX_RAW_ADDR(ea));
  if constexpr (kCheck) {
    Change c{ea, 16, {}, {}};
    std::memcpy(c.was, p, 16);
    Changes().push_back(c);
  }
  page.Mark(base, ea);
  Store(p, v);
}
template <bool kCheck>
MP3_INLINE void PutMask(uint8_t* base, uint32_t ea, uint32_t x, Page& page) {
  if constexpr (kCheck) {
    Change c{ea, 4, {}, {}};
    std::memcpy(c.was, REX_RAW_ADDR(ea), 4);
    Changes().push_back(c);
  }
  page.Mark(base, ea);
  REX_STORE_U32(ea, x);
}
// The check: what was written is kept and taken back, so the original finds what it would have found.
void TakeBack(uint8_t* base) {
  auto& changes = Changes();
  for (Change& c : changes) std::memcpy(c.now, REX_RAW_ADDR(c.at), c.size);
  for (size_t i = changes.size(); i-- > 0;) std::memcpy(REX_RAW_ADDR(changes[i].at), changes[i].was, changes[i].size);
}

// Four quaternions from four matrices' rows.
MP3_INLINE void Quaternions(const uint8_t* const m[4], V out[4]) {
  using X = W<1>;
  V r[3][4];
  for (int k = 0; k < 3; ++k) {
    for (int i = 0; i < 4; ++i) r[k][i] = Load(m[i] + 16 * k);
    SIMDE_MM_TRANSPOSE4_PS(r[k][0], r[k][1], r[k][2], r[k][3]);
  }
  const X a0{{r[0][0]}}, a1{{r[0][1]}}, a2{{r[0][2]}}, b0{{r[1][0]}}, b1{{r[1][1]}}, b2{{r[1][2]}}, c0{{r[2][0]}},
      c1{{r[2][1]}}, c2{{r[2][2]}};
  const X one = Wide<1>(1.0f);
  const X sx = Add(b2, c1), sy = Add(c0, a2), sz = Add(a1, b0);
  const X dx = Sub(b2, c1), dy = Sub(c0, a2), dz = Sub(a1, b0);
  const X trace = Add(Add(a0, b1), c2);
  // Which of the four is the largest: w when the trace is above 0, else the largest of the diagonal.
  const X w = More(trace, Wide<1>(0.0f)), z = And(More(c2, a0), More(c2, b1)), y = More(b1, a0);
  const X e = Add(Sel(w, trace, Sel(z, Sub(Sub(c2, a0), b1), Sel(y, Sub(Sub(b1, c2), a0), Sub(Sub(a0, b1), c2)))), one);
  const X half = Mul(Unit(e), Wide<1>(0.5f));
  out[0] = Mul(Sel(w, dx, Sel(z, sy, Sel(y, sz, e))), half).v[0];
  out[1] = Mul(Sel(w, dy, Sel(z, sx, Sel(y, e, sz))), half).v[0];
  out[2] = Mul(Sel(w, dz, Sel(z, e, Sel(y, sx, sy))), half).v[0];
  out[3] = Mul(Sel(w, e, Sel(z, dz, Sel(y, dy, dx))), half).v[0];
  SIMDE_MM_TRANSPOSE4_PS(out[0], out[1], out[2], out[3]);
}

// Four matrices' rows from four quaternions.
MP3_INLINE void Matrices(const uint8_t* const q[4], V row[3][4]) {
  V x = Load(q[0]), y = Load(q[1]), z = Load(q[2]), w = Load(q[3]);
  SIMDE_MM_TRANSPOSE4_PS(x, y, z, w);
  const V x2 = Add(x, x), y2 = Add(y, y), z2 = Add(z, z), w2 = Add(w, w), one = Splat(1.0f);
  // Differences, sums and the diagonal (the fourth lane is what the original's fourth lane is).
  const V mx = Nms(z2, w, Mul(y, x2)), my = Nms(x2, w, Mul(z, y2)), mz = Nms(y2, w, Mul(x, z2));
  const V sx = Madd(z, x2, Mul(y2, w)), sy = Madd(x, y2, Mul(z2, w)), sz = Madd(y, z2, Mul(x2, w));
  const V ww = Mul(w, w2);
  const V mw = Nms(w2, w, ww), sw = Madd(w, w2, ww), dw = Nms(w, w2, Nms(w, w2, one));
  const V xx = Nms(x, x2, one), yy = Nms(y, y2, one), zz = Nms(z, z2, one);
  const V dx = Nms(z, z2, yy), dy = Nms(x, x2, zz), dz = Nms(y, y2, xx);
  row[0][0] = dx, row[0][1] = sy, row[0][2] = mz, row[0][3] = mw;
  row[1][0] = mx, row[1][1] = dy, row[1][2] = sz, row[1][3] = sw;
  row[2][0] = sx, row[2][1] = my, row[2][2] = dz, row[2][3] = dw;
  for (int k = 0; k < 3; ++k) SIMDE_MM_TRANSPOSE4_PS(row[k][0], row[k][1], row[k][2], row[k][3]);
}

constexpr int32_t kAhead = 8;  // bones prefetched ahead of the one being read

struct Pose {
  uint32_t data, bones;  // the pose's numbers (its bits first), the skeleton's matrices
};
MP3_INLINE bool Find(uint8_t* base, const Loop* j, Pose& p) {
  p.data = REX_LOAD_U32(REX_LOAD_U32(j->self) + 12);
  p.bones = REX_LOAD_U32(REX_LOAD_U32(j->self + 4) + 8);
  return ((p.data | p.bones) & 15) == 0 && j->count > 0;
}

template <bool kCheck>
void From(uint8_t* base, const Loop* j, const Pose& p) {
  const uint8_t* const list = At(base, j->list);
  const uint8_t* const kinds = At(base, j->kinds);
  const uint8_t* const offsets = At(base, j->offsets);
  const uint8_t* const bones = At(base, p.bones);
  const uint8_t* from[4];
  uint32_t to[4];
  uint32_t n = 0, word_at = ~0u, word = 0;
  Page page, mask_page;
  for (int32_t i = 0; i < j->count; ++i) {
    if (i + kAhead < j->count) __builtin_prefetch(bones + (U16(list + 4 * (i + kAhead) + 2) << 6));
    const uint32_t channel = U16(list + 4 * i), bone = U16(list + 4 * i + 2);
    const uint32_t kind = kinds[4 * channel + 1];
    if (kind > 1) continue;
    const uint32_t ea = p.data + (U16(offsets + 2 * channel) & ~15u);
    if (kind == 1) {
      from[n] = bones + (bone << 6);
      to[n] = ea;
      if (++n == 4) {
        V q[4];
        Quaternions(from, q);
        for (int k = 0; k < 4; ++k) Put<kCheck>(base, to[k], q[k], page);
        n = 0;
      }
    } else {
      Put<kCheck>(base, ea, Load(bones + (bone << 6) + 48), page);
    }
    const uint32_t at = p.data + ((channel >> 5) << 2);
    if (at != word_at) {
      if (word_at != ~0u) PutMask<kCheck>(base, word_at, word, mask_page);
      word_at = at;
      word = REX_LOAD_U32(at);
    }
    word &= ~(1u << (channel & 31));
  }
  if (n != 0) {
    const uint32_t have = n;
    for (; n < 4; ++n) from[n] = from[0];
    V q[4];
    Quaternions(from, q);
    for (uint32_t k = 0; k < have; ++k) Put<kCheck>(base, to[k], q[k], page);
  }
  if (word_at != ~0u) PutMask<kCheck>(base, word_at, word, mask_page);
}

template <bool kCheck>
void To(uint8_t* base, const Loop* j, const Pose& p) {
  const uint8_t* const list = At(base, j->list);
  const uint8_t* const kinds = At(base, j->kinds);
  const uint8_t* const offsets = At(base, j->offsets);
  const uint8_t* const data = At(base, p.data);
  const uint8_t* const bones = At(base, p.bones);
  const uint8_t* from[4];
  uint32_t to[4];
  uint32_t n = 0;
  Page page;
  const auto four = [&](uint32_t have) {
    V row[3][4];
    Matrices(from, row);
    for (uint32_t k = 0; k < have; ++k)
      for (uint32_t r = 0; r < 3; ++r) Put<kCheck>(base, to[k] + 16 * r, row[r][k], page);
  };
  for (int32_t i = 0; i < j->count; ++i) {
    if (i + kAhead < j->count) __builtin_prefetch(bones + (U16(list + 4 * (i + kAhead) + 2) << 6), 1);
    const uint32_t channel = U16(list + 4 * i), bone = U16(list + 4 * i + 2);
    if ((U32(data + ((channel >> 5) << 2)) >> (channel & 31)) & 1) continue;
    const uint32_t kind = kinds[4 * channel + 1];
    if (kind > 1) continue;
    const uint8_t* const source = data + (U16(offsets + 2 * channel) & ~15u);
    if (kind == 1) {
      from[n] = source;
      to[n] = p.bones + (bone << 6);
      if (++n == 4) {
        four(4);
        n = 0;
      }
    } else {
      Put<kCheck>(base, p.bones + (bone << 6) + 48, Load(source), page);
    }
  }
  if (n != 0) {
    const uint32_t have = n;
    for (; n < 4; ++n) from[n] = from[0];
    four(have);
  }
}

}  // namespace

void Begin(uint8_t* base, Guest quat, Guest vector, Quats* q) {
  q->on = false;
  q->check = false;
  q->pending = false;
  q->n = 0;
  q->vectors = 0;
  q->declined = 0;
  if (!On()) return;
  anim::TrackLoopTick(); uint8_t state = anim::g_track_state;
  if (state == 0) [[unlikely]]
    state = anim::TrackInit(At(base, anim::kTrackRevTable));
  if (state == 1) return;  // (the track decoder is off, or the reversal table is not what its native needs)
  std::memset(q->omit, 0, sizeof(q->omit));
  std::memset(q->t, 0, sizeof(q->t));
  std::memset(q->now, 0, sizeof(q->now));
  std::memset(q->next, 0, sizeof(q->next));
  q->quat = quat;
  q->vector = vector;
  q->check = VerifyOn();
  q->on = true;
  Count(kClips, 1);
}

bool Quat(PPCContext& ctx, uint8_t* base, uint32_t r1, uint32_t track, uint32_t out, uint32_t frame, float t, Quats* q) {
  const uint8_t* const h = At(base, track);
  const uint32_t omit = h[19], lane = q->n;
  Two c[4];
  bool good = true;
  for (int i = 0; i < 3; ++i) good = good && Channel(base, ChannelAt(track, h, i), h[14 + i], frame, c[i]);
  if (omit == 0) good = good && Channel(base, ChannelAt(track, h, 3), h[17], frame, c[3]);
  if (q->check) [[unlikely]] {
    for (int i = 0; i < (omit == 0 ? 4 : 3); ++i) g_kinds[h[14 + i] > 7 ? 8 : h[14 + i]].fetch_add(1);
    g_omits[omit > 3 ? 4 : omit].fetch_add(1);
  }
  if (!good) [[unlikely]] {
    if (q->pending) Flush(ctx, base, q);  // (the original writes the same stack word)
    ++q->declined;
    return false;
  }
  for (int i = 0; i < 3; ++i) {
    q->now[i][lane] = c[i].now;
    q->next[i][lane] = c[i].next;
  }
  // The two stack words that a vector track after this one reads as its fourth number.
  const uint32_t words = r1 - kFrame;
  q->pending = omit > 3;
  if (omit == 0) {
    q->now[3][lane] = c[3].now;
    q->next[3][lane] = c[3].next;
    PutWord(base, words + kWordNow, c[3].now);
    PutWord(base, words + kWordNext, c[3].next);
  } else if (omit <= 3) {
    PutWord(base, words + kWordNext, c[2].next);
  }
  q->slot = words + kWordNext;
  q->out[lane] = out;
  q->omit[lane] = omit > 3 ? 4 : omit;
  q->t[lane] = t;
  if (q->check) [[unlikely]] {
    q->r1 = r1;
    q->track[lane] = track;
    q->frame[lane] = frame;
    q->words[lane][0] = omit == 0 ? REX_LOAD_U32(words + kWordNow) : 0;
    q->words[lane][1] = omit <= 3 ? REX_LOAD_U32(words + kWordNext) : 0;
  }
  if (++q->n == kBatch) Flush(ctx, base, q);
  return true;
}

bool Vector(PPCContext& ctx, uint8_t* base, uint32_t r1, uint32_t track, uint32_t out, uint32_t frame, float t,
            Quats* q) {
  if (q->pending) Flush(ctx, base, q);
  const uint8_t* const h = At(base, track);
  Two c[3];
  bool good = true;
  for (int i = 0; i < 3; ++i) good = good && Channel(base, ChannelAt(track, h, i), h[14 + i], frame, c[i]);
  if (!good) [[unlikely]] {
    ++q->declined;
    return false;
  }
  // (The original has the next frame where a quaternion has the frame, and leaves the fourth number as it lies there.)
  const uint32_t words = r1 - kFrame;
  const float w_next = Single(REX_LOAD_U32(words + kWordNow)), w_now = Single(REX_LOAD_U32(words + kWordNext));
  ctx.fpscr.enableFlushMode();
  const V b = simde_mm_setr_ps(c[0].next, c[1].next, c[2].next, w_next);
  const V a = simde_mm_setr_ps(c[0].now, c[1].now, c[2].now, w_now);
  const V v = Madd(Sub(b, a), Splat(t), a);
  const uint32_t ea = out & ~15u;
  ++q->vectors;
  if (q->check) [[unlikely]] {
    for (int i = 0; i < 3; ++i) g_kinds[h[14 + i] > 7 ? 8 : h[14 + i]].fetch_add(1);
    uint8_t got[16];
    Store(got, v);
    Run(ctx, base, q->vector, r1, track, out, frame, t);
    if (std::memcmp(got, REX_RAW_ADDR(ea), 16) != 0) {
      Count(kVectorBad, 1);
      if (g_warned.fetch_add(1, std::memory_order_relaxed) < 24)
        REXLOG_WARN("[mpayne3_pose] verify: a vector differs (track {:08X} frame {} t {}): {:08X} {:08X} {:08X} {:08X}, the "
                    "original {:08X} {:08X} {:08X} {:08X}", track, frame, t, U32(got), U32(got + 4), U32(got + 8),
                    U32(got + 12), U32(At(base, ea)), U32(At(base, ea + 4)), U32(At(base, ea + 8)),
                    U32(At(base, ea + 12)));
    }
    return true;
  }
  REX_CARD(ea);
  Store(reinterpret_cast<uint8_t*>(REX_RAW_ADDR(ea)), v);
  return true;
}

void Flush(PPCContext& ctx, uint8_t* base, Quats* q) {
  const uint32_t n = q->n;
  if (n == 0) return;
  ctx.fpscr.enableFlushMode();
  V v[kBatch];
  float left_out[kBatch];
  if (n > 4) {
    Blend<2>(q, v, left_out);
  } else {
    Blend<1>(q, v, left_out);
  }
  Page page;
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t ea = q->out[i] & ~15u;
    page.Mark(base, ea);
    Store(reinterpret_cast<uint8_t*>(REX_RAW_ADDR(ea)), v[i]);
  }
  if (q->pending) PutWord(base, q->slot, left_out[n - 1]);
  q->pending = false;
  q->n = 0;
  Count(kQuats, n);
  if (q->check) [[unlikely]] {
    g_batches[n].fetch_add(1);
    for (uint32_t i = 0; i < n; ++i)
      if (q->omit[i] == 4) std::memcpy(&q->words[i][1], &left_out[i], 4);
    CheckQuats(ctx, base, q, n);
  }
}

void End(PPCContext& ctx, uint8_t* base, Quats* q) {
  Flush(ctx, base, q);
  if (q->vectors != 0) Count(kVectors, q->vectors);
  if (q->declined != 0) [[unlikely]]
    Count(kDeclined, q->declined);
  q->vectors = 0;
  q->declined = 0;
  ReportNow();
}

bool FromMatrices(PPCContext& ctx, uint8_t* base, Loop* j) {
  j->check = false;
  Pose p;
  if (!On() || !Find(base, j, p)) return false;
  ctx.fpscr.enableFlushMode();
  Count(kFrom, uint32_t(j->count));
  if (!VerifyOn()) [[likely]] {
    From<false>(base, j, p);
    return true;
  }
  Changes().clear();
  From<true>(base, j, p);
  TakeBack(base);
  j->check = true;
  return false;
}

bool ToMatrices(PPCContext& ctx, uint8_t* base, Loop* j) {
  j->check = false;
  Pose p;
  if (!On() || !Find(base, j, p)) return false;
  ctx.fpscr.enableFlushMode();
  Count(kTo, uint32_t(j->count));
  if (!VerifyOn()) [[likely]] {
    To<false>(base, j, p);
    return true;
  }
  Changes().clear();
  To<true>(base, j, p);
  TakeBack(base);
  j->check = true;
  return false;
}

void LoopCheck(uint8_t* base, bool to_matrices) {
  for (const Change& c : Changes()) {
    if (std::memcmp(c.now, REX_RAW_ADDR(c.at), c.size) == 0) continue;
    Count(to_matrices ? kToBad : kFromBad, 1);
    if (g_warned.fetch_add(1, std::memory_order_relaxed) < 24)
      REXLOG_WARN("[mpayne3_pose] verify: {} {:08X} differs ({} bytes): {:08X} {:08X} {:08X} {:08X}, the original {:08X} "
                  "{:08X} {:08X} {:08X}", to_matrices ? "a matrix row at" : "a pose's number at", c.at, c.size, U32(c.now),
                  U32(c.now + 4), U32(c.now + 8), U32(c.now + 12), U32(At(base, c.at)), U32(At(base, c.at + 4)),
                  U32(At(base, c.at + 8)), U32(At(base, c.at + 12)));
  }
}

// ---- a scaled pose put on top of another (sub_82D1BDB8)

namespace {

// A value made in one flush mode and used in the other: the compiler does not see that the mode matters, so the work is
// held on its side of the switch.
#if defined(__aarch64__)
#define MP3_PIN(x) __asm__ volatile("" : "+w"(x))
#else
#define MP3_PIN(x) __asm__ volatile("" : "+x"(x))
#endif

// Four singles with the scalar unit's operations (fmadds is one rounding: rex/ppc/fma_single.h).
#if defined(__aarch64__)
MP3_INLINE V Fused(V a, V b, V c) {  // a * b + c
  return simde__m128_from_neon_f32(
      vfmaq_f32(simde__m128_to_neon_f32(c), simde__m128_to_neon_f32(a), simde__m128_to_neon_f32(b)));
}
MP3_INLINE V Minus(V a) { return simde__m128_from_neon_f32(vnegq_f32(simde__m128_to_neon_f32(a))); }

// Four doubles.
struct D {
  float64x2_t v[2];
};
struct M {
  uint64x2_t v[2];
};
#define MP3_D(expression)      \
  D r;                         \
  for (int i = 0; i < 2; ++i)  \
    r.v[i] = (expression);     \
  return r
#define MP3_M(expression)      \
  M r;                         \
  for (int i = 0; i < 2; ++i)  \
    r.v[i] = (expression);     \
  return r
MP3_INLINE D All(double x) { MP3_D(vdupq_n_f64(x)); }
MP3_INLINE D operator+(D a, D b) { MP3_D(vaddq_f64(a.v[i], b.v[i])); }
MP3_INLINE D operator-(D a, D b) { MP3_D(vsubq_f64(a.v[i], b.v[i])); }
MP3_INLINE D operator*(D a, D b) { MP3_D(vmulq_f64(a.v[i], b.v[i])); }
MP3_INLINE D operator/(D a, D b) { MP3_D(vdivq_f64(a.v[i], b.v[i])); }
MP3_INLINE D operator-(D a) { MP3_D(vnegq_f64(a.v[i])); }
MP3_INLINE D Magnitude(D a) { MP3_D(vabsq_f64(a.v[i])); }
MP3_INLINE D SquareRoot(D a) { MP3_D(vsqrtq_f64(a.v[i])); }
MP3_INLINE D Nearest(D a) { MP3_D(vrndiq_f64(a.v[i])); }
MP3_INLINE D Fma(D a, D b, D c) { MP3_D(vfmaq_f64(c.v[i], a.v[i], b.v[i])); }  // a * b + c
MP3_INLINE D Fms(D a, D b, D c) { MP3_D(vfmsq_f64(c.v[i], a.v[i], b.v[i])); }  // c - a * b
MP3_INLINE M Above(D a, D b) { MP3_M(vcgtq_f64(a.v[i], b.v[i])); }
MP3_INLINE M AtLeast(D a, D b) { MP3_M(vcgeq_f64(a.v[i], b.v[i])); }
MP3_INLINE D Pick(M m, D yes, D no) { MP3_D(vbslq_f64(m.v[i], yes.v[i], no.v[i])); }
// x with its sign changed where the whole number n is odd.
MP3_INLINE D OddMinus(D n, D x) {
  MP3_D(vreinterpretq_f64_s64(veorq_s64(vreinterpretq_s64_f64(x.v[i]), vshlq_n_s64(vcvtq_s64_f64(n.v[i]), 63))));
}
MP3_INLINE D Widen(V a) {
  const float32x4_t f = simde__m128_to_neon_f32(a);
  return D{{vcvt_f64_f32(vget_low_f32(f)), vcvt_high_f64_f32(f)}};
}
MP3_INLINE V Narrow(D a) { return simde__m128_from_neon_f32(vcvt_high_f32_f64(vcvt_f32_f64(a.v[0]), a.v[1])); }
#else
MP3_INLINE V Fused(V a, V b, V c) {
  alignas(16) float x[4], y[4], z[4];
  simde_mm_store_ps(x, a);
  simde_mm_store_ps(y, b);
  simde_mm_store_ps(z, c);
  for (int i = 0; i < 4; ++i) z[i] = __builtin_fmaf(x[i], y[i], z[i]);
  return simde_mm_load_ps(z);
}
MP3_INLINE V Minus(V a) { return simde_mm_xor_ps(a, simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000)))); }

struct D {
  double v[4];
};
struct M {
  bool v[4];
};
#define MP3_D(expression)      \
  D r;                         \
  for (int i = 0; i < 4; ++i)  \
    r.v[i] = (expression);     \
  return r
#define MP3_M(expression)      \
  M r;                         \
  for (int i = 0; i < 4; ++i)  \
    r.v[i] = (expression);     \
  return r
MP3_INLINE D All(double x) { MP3_D(x); }
MP3_INLINE D operator+(D a, D b) { MP3_D(a.v[i] + b.v[i]); }
MP3_INLINE D operator-(D a, D b) { MP3_D(a.v[i] - b.v[i]); }
MP3_INLINE D operator*(D a, D b) { MP3_D(a.v[i] * b.v[i]); }
MP3_INLINE D operator/(D a, D b) { MP3_D(a.v[i] / b.v[i]); }
MP3_INLINE D operator-(D a) { MP3_D(-a.v[i]); }
MP3_INLINE D Magnitude(D a) { MP3_D(__builtin_fabs(a.v[i])); }
MP3_INLINE D SquareRoot(D a) { MP3_D(__builtin_sqrt(a.v[i])); }
MP3_INLINE D Nearest(D a) { MP3_D(double(rex::ppc::fctid(a.v[i]))); }
MP3_INLINE D Fma(D a, D b, D c) { MP3_D(__builtin_fma(a.v[i], b.v[i], c.v[i])); }
MP3_INLINE D Fms(D a, D b, D c) { MP3_D(__builtin_fma(-a.v[i], b.v[i], c.v[i])); }
MP3_INLINE M Above(D a, D b) { MP3_M(a.v[i] > b.v[i]); }
MP3_INLINE M AtLeast(D a, D b) { MP3_M(a.v[i] >= b.v[i]); }
MP3_INLINE D Pick(M m, D yes, D no) { MP3_D(m.v[i] ? yes.v[i] : no.v[i]); }
MP3_INLINE D OddMinus(D n, D x) { MP3_D((int64_t(n.v[i]) & 1) != 0 ? -x.v[i] : x.v[i]); }
MP3_INLINE D Widen(V a) {
  alignas(16) float f[4];
  simde_mm_store_ps(f, a);
  MP3_D(double(f[i]));
}
MP3_INLINE V Narrow(D a) { return simde_mm_setr_ps(float(a.v[0]), float(a.v[1]), float(a.v[2]), float(a.v[3])); }
#endif

// The run-time library's numbers for sine and cosine (831A4B10) and for the arc cosine (831A4B88), as the image has them.
constexpr uint32_t kSineAt = 0x831A4B10, kArcAt = 0x831A4B88;
constexpr double kHalfPi = 1.5707963267948966, kPi = 3.141592653589793, kInversePi = 0.3183098861837907;
constexpr double kPiHigh = 3.1415926534682512, kPiLow = 1.2154201012607932e-10;
constexpr double kSine[8] = {-0.16666666666666666,   0.008333333333333165,  -0.0001984126984120184, 2.7557319210152756e-06,
                             -2.5052106798274583e-08, 1.605893649037159e-10, -7.642917806891047e-13, 2.7204790957888847e-15};
constexpr double kArcP[5] = {-27.368494524164255, 57.20822787789173, -39.68886299750488, 10.152522233806463,
                             -0.6967457344735065};
constexpr double kArcQ[5] = {-164.2109671449856, 417.14430248260413, -381.8630336175015, 150.95270841030606,
                             -23.823859153670238};

MP3_INLINE double Double(uint8_t* base, uint32_t ea) {
  const uint64_t bits = uint64_t(U32(At(base, ea))) << 32 | U32(At(base, ea + 4));
  double d;
  std::memcpy(&d, &bits, 8);
  return d;
}
// The numbers are the ones written down here, and the three vectors made at the start are one number each.
constexpr uint32_t kInfinityAt = 0x837D3450, kAbsAt = 0x837D33C0, kOrAt = 0x837D33A0, kTinyAt = 0x831799D0;
bool NumbersGood(uint8_t* base) {
  const auto d = [&](uint32_t ea) { return Double(base, ea); };
  const auto f = [&](uint32_t ea) { return Single(U32(At(base, ea))); };
  bool good = d(kSineAt) == kHalfPi && d(kSineAt + 8) == kInversePi && d(kSineAt + 40) == kPiHigh &&
              d(kSineAt + 48) == kPiLow && f(kSineAt + 28) == 1.0f && f(kSineAt + 36) == 0.5f &&
              d(kSineAt + 16) >= 1000.0 && f(kArcAt + 4) == 1.0f && f(kArcAt + 8) == 2.0f && f(kArcAt + 12) == 0.5f &&
              d(kArcAt + 16) == 0.0 && d(kArcAt + 24) == kHalfPi && d(kArcAt + 32) == kPi && d(kArcAt + 40) == kHalfPi;
  for (uint32_t i = 0; i < 8; ++i) good = good && d(kSineAt + 56 + 8 * i) == kSine[i];
  for (uint32_t i = 0; i < 5; ++i) good = good && d(kArcAt + 48 + 8 * i) == kArcP[i] && d(kArcAt + 88 + 8 * i) == kArcQ[i];
  for (const uint32_t ea : {kInfinityAt, kAbsAt, kOrAt, kTinyAt})
    good = good && U32(At(base, ea)) == U32(At(base, ea + 4)) && U32(At(base, ea)) == U32(At(base, ea + 8));
  for (uint32_t i = 0; i < 4; ++i) good = good && f(0x83179910 + 4 * i) == 1.0f && f(0x83179920 + 4 * i) == 0.5f;
  if (!good) REXLOG_WARN("[mpayne3_pose] the numbers for a scaled pose are not the ones expected: the original does it");
  return good;
}

// The sine of r (the angle less whole half turns), r * (1 + r^2 * (...)): sub_82FADD08's and sub_82FADDE8's last part.
MP3_INLINE D Sine(D r) {
  const D z = r * r;
  D p = Fma(All(kSine[7]), z, All(kSine[6]));
  for (int i = 5; i >= 0; --i) p = Fma(p, z, All(kSine[i]));
  return Fma(p, z, All(1.0)) * r;
}
// acos(w), -1 < w < 1: sub_82FADED8 (other lanes: no number that is used).
MP3_INLINE D ArcCosine(D w) {
  const D one = All(1.0), half = All(0.5), a = Magnitude(w);
  const M far = Above(a, half);
  const D z2 = (one - a) * half;
  const D z = Pick(far, z2, a * a), y = Pick(far, -(SquareRoot(z2) * All(2.0)), a);
  D p = Fma(All(kArcP[4]), z, All(kArcP[3])), q = All(kArcQ[4]) + z;
  p = Fma(p, z, All(kArcP[2]));
  q = Fma(q, z, All(kArcQ[3]));
  p = Fma(p, z, All(kArcP[1]));
  q = Fma(q, z, All(kArcQ[2]));
  p = Fma(p, z, All(kArcP[0]));
  q = Fma(q, z, All(kArcQ[1]));
  p = p * z;
  q = Fma(q, z, All(kArcQ[0]));
  const D r = p * y / q + y;
  const D quarter = All(kHalfPi);
  return Pick(AtLeast(w, All(0.0)), Pick(far, All(0.0), quarter) - r, Pick(far, All(kPi), quarter) + r);
}

struct Pile {  // what waits: quaternions, vectors
  uint32_t n = 0, vectors = 0;
  uint32_t from[4], to[4], v_from[8], v_to[8];
};

template <bool kCheck>
void AddPile(PPCContext& ctx, uint8_t* base, Pile& pile, float weight, Page& page) {
  const uint32_t have = pile.n;
  V x, y, z, w, dx, dy, dz, dw, ax, ay, az;
  if (have != 0) {
    for (uint32_t i = have; i < 4; ++i) pile.from[i] = pile.from[0], pile.to[i] = pile.to[0];
    x = Load(At(base, pile.from[0])), y = Load(At(base, pile.from[1]));
    z = Load(At(base, pile.from[2])), w = Load(At(base, pile.from[3]));
    SIMDE_MM_TRANSPOSE4_PS(x, y, z, w);
    dx = Load(At(base, pile.to[0])), dy = Load(At(base, pile.to[1]));
    dz = Load(At(base, pile.to[2])), dw = Load(At(base, pile.to[3]));
    SIMDE_MM_TRANSPOSE4_PS(dx, dy, dz, dw);
  }
  // The vector unit's part: the quaternions' axes, and the vectors.
  ctx.fpscr.enableFlushMode();
  for (uint32_t i = 0; i < pile.vectors; ++i) {
    V a = Load(At(base, pile.v_from[i])), b = Load(At(base, pile.v_to[i]));
    MP3_PIN(a);
    MP3_PIN(b);
    V r = Madd(a, Splat(weight), b);
    MP3_PIN(r);
    Put<kCheck>(base, pile.v_to[i], r, page);
  }
  pile.vectors = 0;
  if (have == 0) {
    ctx.fpscr.disableFlushMode();
    return;
  }
  {
    MP3_PIN(x);
    MP3_PIN(y);
    MP3_PIN(z);
    const V absolute = Splat(Single(U32(At(base, kAbsAt))));
    const V dot = Add(Mul(z, z), Add(Mul(y, y), Mul(x, x)));
    const V estimate = Root(dot);
    const V e = Sel(simde_mm_cmpeq_ps(estimate, Splat(Single(U32(At(base, kInfinityAt))))), Splat(0.0f), estimate);
    const V f = Nms(dot, Mul(e, e), Splat(1.0f));
    const V large = More(Or(And(dot, absolute), Splat(Single(U32(At(base, kOrAt))))),
                         And(Splat(Single(U32(At(base, kTinyAt)))), absolute));
    const V u = Madd(f, Mul(Splat(0.5f), e), e);
    ax = And(large, Mul(u, x));
    ay = And(large, Mul(u, y));
    az = And(large, Mul(u, z));
    MP3_PIN(ax);
    MP3_PIN(ay);
    MP3_PIN(az);
  }
  ctx.fpscr.disableFlushMode();
  MP3_PIN(ax);
  MP3_PIN(ay);
  MP3_PIN(az);
  MP3_PIN(w);
  // The angle, scaled: the same axis turned by it (sub_8248E3D0); without a usable axis the quaternion stays as it is.
  const D wide = Widen(w);
  const M low = Above(wide, All(-1.0)), high = AtLeast(wide, All(1.0));
  const V arc = Narrow(ArcCosine(wide));
  const V angle = Narrow(Pick(low, Pick(high, All(0.0), Widen(Mul(arc, Splat(2.0f)))), All(double(Single(0x40490FDB)))));
  const V size = Fused(az, az, Fused(ay, ay, Mul(ax, ax)));
  const V turns = And(More(size, Splat(Single(0x3F7FBE77))), More(Mul(angle, angle), Splat(0.0f)));
  const D t = Widen(Mul(Mul(angle, Splat(__builtin_fabsf(weight))), Splat(0.5f)));
  const D ns = Nearest(All(kInversePi) * t), nc = Nearest(All(kInversePi) * (All(kHalfPi) + t));
  const D mc = nc - All(0.5);
  const D rs = Fms(All(kPiLow), ns, Fms(All(kPiHigh), ns, t));
  const D rc = Fms(All(kPiLow), mc, Fms(All(kPiHigh), mc, t));
  const V sine = Narrow(OddMinus(ns, Sine(rs))), cosine = Narrow(OddMinus(nc, Sine(rc)));
  x = Sel(turns, Mul(ax, sine), x);
  y = Sel(turns, Mul(ay, sine), y);
  z = Sel(turns, Mul(az, sine), z);
  w = Sel(turns, cosine, w);
  // The product, in the original's order.
  V rx, ry, rz, rw;
  if (weight < 0.0f) {
    const V f1 = Fused(dx, w, Minus(Mul(dw, x))), f2 = Fused(dx, x, Mul(dw, w));
    const V f10 = Fused(dy, w, Minus(Mul(dw, y))), f9 = Fused(dz, w, Minus(Mul(dw, z)));
    const V f5 = Minus(Fused(dy, z, Minus(f1))), f7 = Fused(dy, y, f2);
    const V f3 = Minus(Fused(dz, x, Minus(f10))), g2 = Minus(Fused(dx, y, Minus(f9)));
    rx = Fused(dz, y, f5);
    rw = Fused(dz, z, f7);
    ry = Fused(dx, z, f3);
    rz = Fused(dy, x, g2);
  } else {
    const V f1 = Fused(dw, w, Minus(Mul(dx, x))), f2 = Fused(dx, z, Mul(dw, y));
    const V f10 = Fused(dw, x, Mul(dx, w)), f8 = Fused(dy, x, Mul(dw, z));
    const V f5 = Minus(Fused(dy, y, Minus(f1))), f7 = Fused(dy, w, f2);
    const V f3 = Fused(dz, y, f10), g2 = Fused(dz, w, f8);
    ry = Minus(Fused(dz, x, Minus(f7)));
    rw = Minus(Fused(dz, z, Minus(f5)));
    rx = Minus(Fused(dy, z, Minus(f3)));
    rz = Minus(Fused(dx, y, Minus(g2)));
  }
  SIMDE_MM_TRANSPOSE4_PS(rx, ry, rz, rw);
  const V result[4] = {rx, ry, rz, rw};
  for (uint32_t i = 0; i < have; ++i) Put<kCheck>(base, pile.to[i], result[i], page);
  pile.n = 0;
}

template <bool kCheck>
void PutSingle(uint8_t* base, uint32_t ea, uint32_t x, Page& page) {
  PutMask<kCheck>(base, ea, x, page);
}

template <bool kCheck>
void AddLoop(PPCContext& ctx, uint8_t* base, const Loop* j, uint32_t to, uint32_t from, float weight) {
  const uint8_t* const kinds = At(base, j->kinds);
  const uint8_t* const offsets = At(base, j->offsets);
  const uint8_t* const source = At(base, from);
  Page page;
  Pile pile;
  // The flush mode is left as the original leaves it: the last number's unit's, or as it was without one.
  bool vector_last = (ctx.fpscr.csr & ctx.fpscr.FlushMask) != 0;
  ctx.fpscr.disableFlushMode();
  for (int32_t i = 0; i < j->count; ++i) {
    if ((U32(source + ((i >> 5) << 2)) >> (i & 31)) & 1) continue;
    const uint32_t kind = kinds[4 * i], offset = U16(offsets + 2 * i);
    if (kind == 1) {
      vector_last = false;
      pile.from[pile.n] = (from + offset) & ~15u;
      pile.to[pile.n] = to + offset;
      if (++pile.n == 4) AddPile<kCheck>(ctx, base, pile, weight, page);
    } else if (kind == 0) {
      vector_last = true;
      pile.v_from[pile.vectors] = (from + offset) & ~15u;
      pile.v_to[pile.vectors] = (to + offset) & ~15u;
      if (++pile.vectors == 8) AddPile<kCheck>(ctx, base, pile, weight, page);
    } else if (kind == 2) {
      vector_last = false;
      float a = Single(U32(source + offset)), b = Single(U32(At(base, to + offset)));
      MP3_PIN(a);
      MP3_PIN(b);
      const float r = __builtin_fmaf(a, weight, b);
      uint32_t bits;
      std::memcpy(&bits, &r, 4);
      PutSingle<kCheck>(base, to + offset, bits, page);
    } else if (kind == 3) {
      const double wide = double(weight), little = double(Single(0x3A83126F));
      if (!(__builtin_fabs(wide) > little)) continue;
      vector_last = false;
      uint32_t add = U32(source + offset);
      if (__builtin_fabsf(weight - 1.0f) > Single(0x3A83126F))
        add = uint32_t(rex::ppc::fctiwz(double(float(double(int32_t(add))) * weight)));
      PutSingle<kCheck>(base, to + offset, U32(At(base, to + offset)) + add, page);
    }
  }
  if ((pile.n | pile.vectors) != 0) AddPile<kCheck>(ctx, base, pile, weight, page);
  if (vector_last) ctx.fpscr.enableFlushMode();
}

bool AddOn() {
  static const bool on = REXCVAR_GET(mpayne3_pose_add);
  return on && banjo::renut_gpu::g_ab_off.load(std::memory_order_relaxed) != 970;
}

}  // namespace

bool AddScaled(PPCContext& ctx, uint8_t* base, Loop* j, double weight) {
  j->check = false;
  if (!AddOn()) return false;
  static const bool good = NumbersGood(base);
  const float w = float(weight);
  const uint32_t to = REX_LOAD_U32(REX_LOAD_U32(j->self) + 12), from = REX_LOAD_U32(j->list + 12);
  // (A weight that is not a single, 64 and above or -0 does not come up; the original does those.)
  if (!good || double(w) != weight || !(__builtin_fabsf(w) < 64.0f) || (w == 0.0f && __builtin_signbit(w)) ||
      ((to | from) & 15) != 0 || to == from) [[unlikely]]
    return false;
  g_added.fetch_add(uint32_t(j->count), std::memory_order_relaxed);
  if (!VerifyOn()) [[likely]] {
    AddLoop<false>(ctx, base, j, to, from, w);
    return true;
  }
  Changes().clear();
  AddLoop<true>(ctx, base, j, to, from, w);
  TakeBack(base);
  j->check = true;
  return false;
}

void AddCheck(uint8_t* base) {
  for (const Change& c : Changes()) {
    const uint8_t* const want = At(base, c.at);
    if (std::memcmp(c.now, want, c.size) == 0) continue;
    bool zeros = true;  // only a zero's sign (the generated code's own follows the compiler: rex/ppc/fpu_fma.h)
    for (uint32_t i = 0; i < c.size; i += 4) zeros = zeros && (U32(c.now + i) == U32(want + i) ||
                                                               ((U32(c.now + i) | U32(want + i)) << 1) == 0);
    if (zeros) {
      g_add_zeros.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    g_add_bad.fetch_add(1, std::memory_order_relaxed);
    if (g_warned.fetch_add(1, std::memory_order_relaxed) < 24)
      REXLOG_WARN("[mpayne3_pose] verify: a scaled pose's number at {:08X} differs ({} bytes): {:08X} {:08X} {:08X} {:08X}, the "
                  "original {:08X} {:08X} {:08X} {:08X}", c.at, c.size, U32(c.now), U32(c.now + 4), U32(c.now + 8),
                  U32(c.now + 12), U32(want), U32(want + 4), U32(want + 8), U32(want + 12));
  }
}

}  // namespace mpayne3::pose
