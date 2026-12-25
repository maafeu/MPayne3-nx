// MPayne3-nx (2026-12-15): app/src/mpayne3_bink.cpp's cores against the game's own instructions, on random blocks and
// random coefficient streams. The originals are not in the repository: ppc2c.py (a scratch tool) writes them to
// orig.cpp from the disassembly, as orig_put, orig_twice, orig_add and orig_coefs(memory, registers).
//   clang++ -std=c++20 -O2 -DMP3_BINK_TEST -Iapp/src tools/tests/bink_test.cpp app/src/mpayne3_bink.cpp orig.cpp
#include "cpu/hot/mp3_bink_natives.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

void orig_put(uint8_t* m, uint64_t* r);
void orig_twice(uint8_t* m, uint64_t* r);
void orig_add(uint8_t* m, uint64_t* r);
void orig_coefs(uint8_t* m, uint64_t* r);

namespace {
std::mt19937_64 g_rng(20261215);
uint32_t Rnd(uint32_t n) { return uint32_t(g_rng() % n); }
constexpr uint32_t kStack = 0x80000, kBlock = 0x81000, kPixels = 0x10000, kOther = 0x40000;
constexpr uint32_t kStream = 0xA0000, kReader = 0x82000;
void W32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(p, &v, 4); }
void W16(uint8_t* p, uint32_t v) { const uint16_t w = __builtin_bswap16(uint16_t(v)); std::memcpy(p, &w, 2); }
uint32_t R32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return __builtin_bswap32(v); }
}  // namespace

int main() {
  using namespace mpayne3::bink;
  // The addresses used lie below 1 MB, and the quantisers at 0x821DAB80, where the third form finds them itself.
  std::vector<uint8_t> whole(0x821DC000u, 0);
  uint8_t* m = whole.data();
  uint64_t bad = 0, blocks = 0, only_first = 0;
  const uint32_t table = 0x821DAB80u;
  for (int it = 0; it < 3000000 && bad < 5; ++it) {
    const int mode = it % 3;
    const uint32_t wide = mode == kTwice ? 16 : 8;
    const uint32_t stride = 16 * (1 + Rnd(40)), src_stride = mode == kAdd ? 8 + Rnd(600) : 0;
    const uint32_t index = Rnd(16), quant = table + (index << 8);
    uint8_t coefs[128] = {}, q[256];
    const int kind = int(Rnd(6));
    for (int i = 0; i < 64; ++i) {
      uint32_t c = 0;
      if (kind == 0) c = uint32_t(g_rng());                                           // anything
      if (kind == 1 && Rnd(4) == 0) c = Rnd(4096) - 2048;                             // plausible, sparse
      if (kind == 2 && i < 8) c = uint32_t(g_rng());                                  // the first row only
      if (kind == 3 && i == 0) c = uint32_t(g_rng());                                 // the first value only
      if (kind == 4 && (i & 7) < 3 && i < 24) c = Rnd(2048) - 1024;                   // a corner
      if (kind == 5 && Rnd(20) == 0) c = uint32_t(g_rng());                           // a few of any size
      W16(coefs + 2 * i, c);
      W32(q + 4 * i, Rnd(3) ? Rnd(1 << 20) : uint32_t(g_rng()));
    }
    std::memcpy(m + kBlock, coefs, 128);
    std::memcpy(m + quant, q, 256);
    const uint32_t dst = kPixels + 8 * Rnd(64), src = kOther + Rnd(4096);
    const size_t area = 16 * 656 + 1024;
    for (size_t i = 0; i < area; i += 8) {
      const uint64_t v = g_rng();
      std::memcpy(m + kPixels + i, &v, 8);
      const uint64_t w = g_rng();
      std::memcpy(m + kOther + i, &w, 8);
    }
    std::vector<uint8_t> before(m + kPixels, m + kPixels + area);
    uint64_t r[32] = {};
    for (auto& x : r) x = g_rng();
    r[1] = kStack;
    r[3] = dst;
    r[4] = stride;
    r[5] = kBlock;
    r[6] = mode == kAdd ? index : quant;
    r[7] = src;
    r[8] = src_stride;
    (mode == kPut ? orig_put : mode == kTwice ? orig_twice : orig_add)(m, r);
    std::vector<uint8_t> want(m + kPixels, m + kPixels + area);
    std::memcpy(m + kPixels, before.data(), area);
    BlockPixels(mode, m + dst, stride, m + kBlock, m + quant, m + src, src_stride);
    ++blocks;
    only_first += kind == 2 || kind == 3;
    if (std::memcmp(want.data(), m + kPixels, area) != 0) {
      ++bad;
      size_t at = 0;
      while (want[at] == m[kPixels + at]) ++at;
      std::printf("block differs: mode %d kind %d stride %u at +%lld\n", mode, kind, stride,
                  (long long)(int64_t(at) - int64_t(dst - kPixels)));
    }
  }
  std::printf("blocks: %llu compared (%llu with a first row only), %llu differ\n", (unsigned long long)blocks,
              (unsigned long long)only_first, (unsigned long long)bad);

  uint64_t lists = 0, differ = 0, words = 0, empty = 0;
  for (int it = 0; it < 2000000 && differ < 5; ++it) {
    const int density = int(Rnd(4));
    for (int i = 0; i < 160; ++i) {
      uint32_t v = uint32_t(g_rng());
      if (density == 1) v &= uint32_t(g_rng());
      if (density == 2) v &= uint32_t(g_rng()) & uint32_t(g_rng());
      if (density == 3) v |= uint32_t(g_rng());
      W32(m + kStream + 4 * i, v);
    }
    const uint32_t left = Rnd(33);
    uint32_t word = uint32_t(g_rng());
    if (left < 32) word &= (1u << left) - 1;
    uint8_t state[12], start[128];
    W32(state, word);
    W32(state + 4, kStream + 4 * Rnd(4));
    W32(state + 8, left);
    for (auto& b : start) b = uint8_t(g_rng());
    std::memcpy(m + kReader, state, 12);
    std::memcpy(m + kBlock, start, 128);
    uint64_t r[32] = {};
    for (auto& x : r) x = g_rng();
    r[1] = kStack;
    r[3] = kBlock;
    r[4] = kReader;
    orig_coefs(m, r);
    uint32_t w = R32(state), n = R32(state + 8);
    const uint8_t* p = m + R32(state + 4);
    const bool ok = ReadCoefs(start, &w, &n, &p);
    ++lists;
    words += (p - m) - R32(state + 4);
    uint32_t any = 0;
    for (int i = 2; i < 128; ++i) any |= start[i];
    empty += any == 0;
    if (!ok || std::memcmp(start, m + kBlock, 128) != 0 || R32(m + kReader) != w || R32(m + kReader + 8) != n ||
        R32(m + kReader + 4) != uint32_t(p - m)) {
      ++differ;
      std::printf("list %d differs: taken %d, block %s, reader %08X %08X %u, original %08X %08X %u\n", it, ok,
                  std::memcmp(start, m + kBlock, 128) ? "differs" : "same", w, uint32_t(p - m), n, R32(m + kReader),
                  R32(m + kReader + 4), R32(m + kReader + 8));
    }
  }
  std::printf("coefficient lists: %llu compared (%.1f bytes of stream each, %llu empty), %llu differ\n",
              (unsigned long long)lists, double(words) / double(lists), (unsigned long long)empty,
              (unsigned long long)differ);

  // The time, for scale only: the PC is not the console.
  const auto time = [&](const char* name, auto&& f) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000000; ++i) f(i);
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / 2000000;
    std::printf("  %-28s %6.1f ns\n", name, ns);
  };
  for (int i = 0; i < 64; ++i) W16(m + kBlock + 2 * i, Rnd(6) == 0 ? Rnd(512) - 256 : 0);
  time("block, original", [&](int) {
    uint64_t r[32] = {};
    r[1] = kStack, r[3] = kPixels, r[4] = 640, r[5] = kBlock, r[6] = table;
    orig_put(m, r);
  });
  time("block, vectors", [&](int) { BlockPixels(kPut, m + kPixels, 640, m + kBlock, m + table, nullptr, 0); });
  const uint32_t w0 = 0x56;  // six planes
  for (int i = 0; i < 160; ++i) W32(m + kStream + 4 * i, uint32_t(g_rng()) & uint32_t(g_rng()));
  time("coefficients, original", [&](int i) {
    W32(m + kReader, w0);
    W32(m + kReader + 4, kStream + 4 * (i & 63));
    W32(m + kReader + 8, 8);
    uint64_t r[32] = {};
    r[1] = kStack, r[3] = kBlock, r[4] = kReader;
    orig_coefs(m, r);
  });
  time("coefficients, window", [&](int i) {
    uint32_t w = w0, n = 8;
    const uint8_t* p = m + kStream + 4 * (i & 63);
    ReadCoefs(m + kBlock, &w, &n, &p);
  });
  return bad || differ ? 1 : 0;
}
