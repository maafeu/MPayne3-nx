// MPayne3-nx (2026-12-15): app/src/cpu/hot/mp3_filter_natives.h's cascade against the game's own instructions, on
// random filters, samples and states. The original is not in the repository: ppc2c_fp.py (a scratch tool) writes it to
// orig.cpp from the disassembly, as orig_cascade(memory, registers).
//   clang++ -std=c++20 -O2 -mfma -mssse3 -ffp-contract=off -DMP3_FILTER_TEST -Iapp/src tools/tests/filter_test.cpp orig.cpp
#include "cpu/hot/mp3_filter_natives.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

void orig_cascade(uint8_t* m, uint64_t* r);

namespace {
std::mt19937_64 g_rng(20261215);
uint32_t Rnd(uint32_t n) { return uint32_t(g_rng() % n); }
void W32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(p, &v, 4); }
void WF(uint8_t* p, float f) { uint32_t u; std::memcpy(&u, &f, 4); W32(p, u); }
float RF(const uint8_t* p) { uint32_t u; std::memcpy(&u, p, 4); u = __builtin_bswap32(u); float f; std::memcpy(&f, &u, 4); return f; }
float Unit() { return float(double(g_rng() >> 11) * 0x1p-53 * 2 - 1); }
}  // namespace

int main() {
  using namespace mpayne3::filter;
  std::vector<uint8_t> whole(0x821DC000u, 0);
  uint8_t* m = whole.data();
  constexpr uint32_t kObj = 0x20000, kIo = 0x30000, kFmt = 0x10000, kStack = 0x80000;
  uint64_t bad = 0, calls = 0, samples = 0, extreme = 0;
  double t_orig = 0, t_new = 0;
  for (int it = 0; it < 400000 && bad < 5; ++it) {
    const uint32_t n = Rnd(4) ? 256 : 1 + Rnd(512), channels = 1 + Rnd(6), mask = Rnd(3) ? 63 : Rnd(256);
    const bool two = Rnd(2), big = Rnd(8) == 0;
    // A stable filter by its poles, or any coefficients of moderate size; 'big': a float of any finite exponent.
    const auto any = [&] { uint32_t u = uint32_t(g_rng()); if ((u >> 23 & 255) == 255) u ^= 1u << 23; float f; std::memcpy(&f, &u, 4); return f; };
    const float q = std::fabs(Unit()), w = 3.14159f * std::fabs(Unit());
    float a[5] = {Unit(), Unit(), Unit(), -2 * q * std::cos(w), q * q};
    if (big) for (float& x : a) x = Rnd(4) ? any() : Unit();
    for (int k = 0; k < 5; ++k) WF(m + kObj + 156 + 4 * k, a[k]);
    for (uint32_t k = 0; k < 4; ++k)
      for (uint32_t c = 0; c < 6; ++c) WF(m + kObj + kFilterState[k] + 4 * c, big && Rnd(2) ? any() : Rnd(8) ? Unit() : 1e-42f * Unit());
    m[kObj + 276] = uint8_t(mask);
    m[kObj + 277] = two;
    m[kFmt + 20] = 0;
    const int kind = int(Rnd(5));
    for (uint32_t i = 0; i < n * channels; ++i) {
      float x = kind == 0 ? Unit() : kind == 1 ? 0.0f : kind == 2 ? std::ldexp(Unit(), -int(Rnd(160))) : Unit() * 0.1f;
      if (kind == 3 && i % n > 8) x = 0;  // an impulse: the states run out into denormals
      if (big && Rnd(16) == 0) x = any();
      WF(m + kIo + 4 * i, x);
    }
    std::vector<uint8_t> obj(m + kObj, m + kObj + 288), io(m + kIo, m + kIo + 4 * n * channels);
    uint64_t r[32] = {};
    for (auto& x : r) x = g_rng();
    r[1] = kStack; r[3] = kObj; r[4] = kFmt; r[5] = kIo; r[6] = n; r[7] = channels;
    const auto t0 = std::chrono::steady_clock::now();
    orig_cascade(m, r);
    const auto t1 = std::chrono::steady_clock::now();
    CascadeJob j;
    j.channels = 0;
    for (uint32_t c = 0; c < channels; ++c) if (mask >> c & 1) j.io[j.channels++] = io.data() + 4 * n * c;
    j.n = n; j.two = two; j.b0 = a[0]; j.b1 = a[1]; j.b2 = a[2]; j.a1 = a[3]; j.a2 = a[4];
    for (uint32_t k = 0; k < 4; ++k)
      for (uint32_t c = 0; c < kFilterLanes; ++c) j.state[k][c] = c < j.channels ? RF(obj.data() + kFilterState[k] + 4 * c) : 0.0f;
    if (j.channels) CascadeAll(j);
    for (uint32_t k = 0; k < 4; ++k)
      for (uint32_t c = 0; c < j.channels; ++c) WF(obj.data() + kFilterState[k] + 4 * c, j.state[k][c]);
    const auto t2 = std::chrono::steady_clock::now();
    t_orig += std::chrono::duration<double>(t1 - t0).count();
    t_new += std::chrono::duration<double>(t2 - t1).count();
    ++calls;
    samples += uint64_t(n) * j.channels;
    // Bits equal, or both a NaN (the payload is the host's).
    const auto same = [&](const uint8_t* p, const uint8_t* q2, size_t bytes) {
      for (size_t i = 0; i < bytes; i += 4) {
        if (std::memcmp(p + i, q2 + i, 4) == 0) continue;
        if (std::isnan(RF(p + i)) && std::isnan(RF(q2 + i))) { ++extreme; continue; }
        std::printf("differs at %zu: %08x %08x\n", i, __builtin_bswap32(*(const uint32_t*)(p + i)), __builtin_bswap32(*(const uint32_t*)(q2 + i)));
        return false;
      }
      return true;
    };
    if (!same(m + kIo, io.data(), io.size()) || !same(m + kObj, obj.data(), obj.size())) {
      ++bad;
      std::printf("call %d differs: n %u channels %u mask %x two %d kind %d big %d\n", it, n, channels, mask, two, kind, big);
    }
  }
  std::printf("%llu calls, %llu samples, %llu differ; %llu words a NaN in both with another payload; ns a call %.0f -> %.0f\n",
              (unsigned long long)calls, (unsigned long long)samples, (unsigned long long)bad, (unsigned long long)extreme,
              t_orig / double(calls) * 1e9, t_new / double(calls) * 1e9);
  return bad != 0;
}
