// MPayne3-nx (2026-12-16): a tiled texture level copied tile by tile in memory order (timing only: the same bytes).
//
// The first frame of a new scene draws hundreds of textures for the first time. On the console the render thread was busy
// for 285 to 720 ms of that frame (the nightclub, the airport, the police chapter, the boat's cuts: runs R42 to R45), and
// the upload ring grew by some 112 MB in it. ReadLevel (renut_engine/gpu/render/textures.cpp) goes along the picture's
// rows: for every 16 bytes one address calculation and one memcpy call, and the next 16 bytes are somewhere else in the
// tile, so nearly every 64 bytes wait for memory twice (the read and the write).
//
// The Xbox 360's tiles are 32x32 blocks; a tile's blocks lie in one piece of memory (4, 8 or 16 KB for blocks of 4, 8, 16
// bytes), and a row of tiles lies one after the other. 64 bytes of it are two pieces of 32 bytes in two rows of the
// picture, one under the other. Here the tile is read from its first byte to its last, 64 bytes at a time, the byte swap
// on the way, with the lines asked for ahead: the read's 1,280 and 256 bytes, the write's one tile to the right.
//
// The places come from the game's own formula (TiledOffset2D), turned round once at the start and checked for every block
// of a tile; a format whose check fails keeps the old way. Levels that are not whole tiles wide or high finish the old way.
//
// mpayne3_untile_tiles (true). mpayne3_untile_verify (false): every such level also the old way, compared.
// The log: a line for each frame whose levels took 30 ms or more (the first 60), and the cost a KB once a minute.
#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SWITCH__)
#include <switch.h>
#else
#include <chrono>
#endif
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "renut_engine/gpu/render/mp3_untile.h"

namespace renut::gpu {
uint32_t TiledOffset2D(uint32_t x, uint32_t y, uint32_t pitch_blocks, uint32_t log2_block_bytes);  // texture_layout.h
void SwapEndian(uint32_t endian, const void* src, void* dst, size_t bytes);                        // format.h
}  // namespace renut::gpu

REXCVAR_DEFINE_BOOL(mpayne3_untile_tiles, true, "MPayne3",
                    "A tiled texture level copied tile by tile in memory order, with a prefetch (timing only: "
                    "app/src/mpayne3_untile.cpp). false: along the picture's rows, as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_untile_verify, false, "MPayne3",
                    "Each level copied tile by tile is also copied the old way and compared (a check, slow)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::untile {
namespace {

constexpr uint32_t kTile = 32;  // blocks

struct Table {
  bool ok = false;
  uint32_t lines = 0;     // 64-byte pieces of a tile
  uint8_t y[256] = {};    // the upper row of the piece
  uint16_t x[256] = {};   // its first byte in that row
};

// The piece at offset 64 * i of a tile: bytes 0-15 and 32-47 at (x, y), 16-31 and 48-63 at (x, y + 1).
Table Build(uint32_t log2) {
  using renut::gpu::TiledOffset2D;
  Table t;
  const uint32_t block = 1u << log2, tile_bytes = kTile * kTile * block, half = 16 / block;
  t.lines = tile_bytes / 64;
  bool seen[256] = {};
  uint32_t found = 0;
  for (uint32_t y = 0; y < kTile; y += 2) {
    for (uint32_t x = 0; x < kTile; x += 2 * half) {
      const uint32_t at = TiledOffset2D(x, y, kTile, log2);
      if (at % 64 != 0 || at >= tile_bytes || seen[at / 64]) return t;
      for (uint32_t b = 0; b < 2 * half; ++b) {
        const uint32_t in = (b / half) * 32 + (b % half) * block;
        if (TiledOffset2D(x + b, y, kTile, log2) != at + in || TiledOffset2D(x + b, y + 1, kTile, log2) != at + in + 16)
          return t;
        // The tile's own place: tiles one after the other along a row, rows of tiles one after the other.
        for (const uint32_t pitch : {32u, 64u, 160u, 256u, 1024u}) {
          for (uint32_t ty = 0; ty < 5; ++ty) {
            const uint32_t tx = (pitch / kTile) - 1;
            if (TiledOffset2D(x + b + tx * kTile, y + ty * kTile, pitch, log2) !=
                (ty * (pitch / kTile) + tx) * tile_bytes + at + in)
              return t;
          }
        }
      }
      seen[at / 64] = true;
      t.y[at / 64] = uint8_t(y);
      t.x[at / 64] = uint16_t(x * block);
      ++found;
    }
  }
  t.ok = found == t.lines;
  return t;
}

const Table& TableFor(uint32_t log2) {
  static const Table tables[3] = {Build(2), Build(3), Build(4)};
  return tables[log2 - 2];
}

#if defined(__aarch64__)
template <int kEndian>
inline uint8x16_t Swap(uint8x16_t v) {
  if constexpr (kEndian == 1) return vrev16q_u8(v);
  if constexpr (kEndian == 2) return vrev32q_u8(v);
  if constexpr (kEndian == 3) return vreinterpretq_u8_u16(vrev32q_u16(vreinterpretq_u16_u8(v)));
  return v;
}
#endif

template <int kEndian>
void Run(const uint8_t* in, uint32_t tiles, const uint32_t* at, uint32_t lines, uint8_t* out, uint32_t pitch,
         uint32_t tile_row_bytes) {
  for (uint32_t t = 0; t < tiles; ++t, out += tile_row_bytes) {
    for (uint32_t i = 0; i < lines; ++i, in += 64) {
      uint8_t* const a = out + at[i];
      uint8_t* const b = a + pitch;
#if defined(__aarch64__)
      __asm__ volatile("prfm pldl2strm, [%0, #1280]\n\tprfm pldl1strm, [%0, #256]" : : "r"(in));
      __asm__ volatile("prfm pstl1keep, [%0]\n\tprfm pstl1keep, [%1]" : : "r"(a + tile_row_bytes), "r"(b + tile_row_bytes));
      const uint8x16_t v0 = vld1q_u8(in), v1 = vld1q_u8(in + 16), v2 = vld1q_u8(in + 32), v3 = vld1q_u8(in + 48);
      vst1q_u8(a, Swap<kEndian>(v0));
      vst1q_u8(a + 16, Swap<kEndian>(v2));
      vst1q_u8(b, Swap<kEndian>(v1));
      vst1q_u8(b + 16, Swap<kEndian>(v3));
#else
      alignas(16) uint8_t v[64];
      renut::gpu::SwapEndian(kEndian, in, v, 64);
      std::memcpy(a, v, 16);
      std::memcpy(a + 16, v + 32, 16);
      std::memcpy(b, v + 16, 16);
      std::memcpy(b + 16, v + 48, 16);
#endif
    }
  }
}

uint64_t Now() {
#if defined(__SWITCH__)
  return armGetSystemTick();
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}
double Ms(uint64_t ticks) {
#if defined(__SWITCH__)
  return double(armTicksToNs(ticks)) * 1.0e-6;
#else
  return double(ticks) * 1.0e3 * std::chrono::steady_clock::period::num / std::chrono::steady_clock::period::den;
#endif
}

// The render thread's alone (a level's caller is always that thread).
struct Totals {
  uint64_t ticks[3] = {}, bytes[3] = {}, levels[3] = {};
};
Totals g_all, g_this_frame;
uint64_t g_frame_seen = 0, g_last_line = 0;
uint32_t g_frames_logged = 0;

double NsPerKb(const Totals& t, int k) { return t.bytes[k] ? Ms(t.ticks[k]) * 1.0e6 / (double(t.bytes[k]) / 1024.0) : 0.0; }
double Mb(uint64_t bytes) { return double(bytes) / 1048576.0; }

}  // namespace

bool Verify() {
  static const bool on = REXCVAR_GET(mpayne3_untile_verify);
  return on;
}

// Whether levels of this block size are copied tile by tile.
bool On(uint32_t log2) {
  static const bool on = REXCVAR_GET(mpayne3_untile_tiles);
  return on && log2 >= 2 && log2 <= 4 && TableFor(log2).ok;
}

// One row of whole tiles: 'in' the row's first tile, 'out' its upper left block in the picture.
void Row(const uint8_t* in, uint32_t tiles, uint32_t log2, uint32_t endian, uint8_t* out, uint32_t pitch) {
  const Table& t = TableFor(log2);
  uint32_t at[256];
  for (uint32_t i = 0; i < t.lines; ++i) at[i] = uint32_t(t.y[i]) * pitch + t.x[i];
  const uint32_t tile_row_bytes = kTile << log2;
  switch (endian & 3) {
    case 1: return Run<1>(in, tiles, at, t.lines, out, pitch, tile_row_bytes);
    case 2: return Run<2>(in, tiles, at, t.lines, out, pitch, tile_row_bytes);
    case 3: return Run<3>(in, tiles, at, t.lines, out, pitch, tile_row_bytes);
    default: return Run<0>(in, tiles, at, t.lines, out, pitch, tile_row_bytes);
  }
}

uint64_t Begin() { return Now(); }

// kind: 0 tiled, along the rows; 1 tiled, tile by tile; 2 linear.
void End(uint64_t begin, uint64_t bytes, int kind, uint64_t frame) {
  const uint64_t now = Now();
  if (frame != g_frame_seen) {
    const Totals& f = g_this_frame;
    const double ms = Ms(f.ticks[0] + f.ticks[1] + f.ticks[2]);
    if (ms >= 30.0 && g_frames_logged < 60) {
      ++g_frames_logged;
      REXLOG_INFO("[mpayne3_untile] frame {}: {:.1f} ms copying texture levels: {} tile by tile {:.1f} MB in {:.1f} ms, {} along "
                  "the rows {:.1f} MB in {:.1f} ms, {} linear {:.1f} MB in {:.1f} ms",
                  g_frame_seen, ms, f.levels[1], Mb(f.bytes[1]), Ms(f.ticks[1]), f.levels[0], Mb(f.bytes[0]),
                  Ms(f.ticks[0]), f.levels[2], Mb(f.bytes[2]), Ms(f.ticks[2]));
    }
    g_this_frame = Totals{};
    g_frame_seen = frame;
  }
  for (Totals* t : {&g_all, &g_this_frame}) {
    t->ticks[kind] += now - begin;
    t->bytes[kind] += bytes;
    ++t->levels[kind];
  }
  if (g_last_line == 0) g_last_line = now;
  if (Ms(now - g_last_line) < 60000.0) return;
  g_last_line = now;
  REXLOG_INFO("[mpayne3_untile] levels so far: tile by tile {} of {:.1f} MB, {:.0f} ns a KB; along the rows {} of {:.1f} MB, "
              "{:.0f} ns a KB; linear {} of {:.1f} MB, {:.0f} ns a KB",
              g_all.levels[1], Mb(g_all.bytes[1]), NsPerKb(g_all, 1), g_all.levels[0], Mb(g_all.bytes[0]),
              NsPerKb(g_all, 0), g_all.levels[2], Mb(g_all.bytes[2]), NsPerKb(g_all, 2));
}

void Compared(const uint8_t* a, const uint8_t* b, uint32_t row_bytes, uint32_t rows, uint32_t pitch, uint32_t log2,
              uint32_t endian) {
  static uint64_t levels = 0, bytes = 0, wrong = 0;
  uint32_t first = rows;
  for (uint32_t y = 0; y < rows && first == rows; ++y)
    if (std::memcmp(a + size_t(y) * pitch, b + size_t(y) * pitch, row_bytes) != 0) first = y;
  ++levels;
  bytes += uint64_t(row_bytes) * rows;
  if (first != rows && wrong++ < 20)
    REXLOG_ERROR("[mpayne3_untile] DIFFERS: {} bytes x {} rows, blocks of {}, endian {}: from row {}", row_bytes, rows,
                 1u << log2, endian, first);
  if ((levels & (levels - 1)) == 0 || levels % 1024 == 0)
    REXLOG_INFO("[mpayne3_untile] compared {} levels ({:.1f} MB): {} differ", levels, Mb(bytes), wrong);
}

}  // namespace mpayne3::untile
