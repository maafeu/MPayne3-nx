// MPayne3-nx (2026-12-16): ReadLevelTiles, the uploads' ReadLevelParallel with whole tiles copied in memory order
// (app/src/mpayne3_untile.cpp). Included by textures.cpp only, at its end: GCC's trained profile knows the functions of a
// file by their number and their line, and a new one before them would cost them theirs.
#pragma once

namespace renut::gpu {
namespace {

[[gnu::noinline]] void ReadLevelTiles(const TextureFormatInfo &info, const TextureFetch &fetch, const LevelSource &src,
                                      uint32_t blocks_w, uint32_t blocks_h, uint32_t depth, uint8_t *dst,
                                      uint32_t dst_row_pitch, uint32_t dst_slice_pitch) {
  namespace untile = ::mpayne3::untile;
  constexpr uint32_t kTile = 32;
  const uint64_t begin = untile::Begin();
  const uint64_t bytes = uint64_t(blocks_w) * blocks_h * depth * info.guest_block_bytes;
  const uint32_t log2 = uint32_t(std::countr_zero(info.guest_block_bytes));
  const bool tiles = fetch.Tiled() && fetch.Dimension() != TextureDimension::Tex3D && depth == 1 &&
                     info.conversion == TexelConversion::Copy && info.host_block_bytes == info.guest_block_bytes &&
                     blocks_w >= kTile && blocks_h >= kTile && (src.x_blocks | src.y_blocks) % kTile == 0 &&
                     untile::On(log2);
  if (!tiles) {
    ReadLevelParallel(info, fetch, src, blocks_w, blocks_h, depth, dst, dst_row_pitch, dst_slice_pitch);
    untile::End(begin, bytes, fetch.Tiled() ? 0 : 2, g_frame);
    return;
  }
  const uint32_t endian = fetch.Endian();
  const uint32_t tiles_per_row = (src.pitch_blocks + kTile - 1) / kTile, across = blocks_w / kTile;
  const uint32_t whole = across * kTile, rows_of_tiles = (blocks_h + kTile - 1) / kTile;
  static std::vector<uint8_t> check[2];  // mpayne3_untile_verify (the render thread's)
  uint8_t *const out = [&] {
    if (!untile::Verify()) return dst;
    for (auto &c : check)
      if (c.size() < size_t(dst_row_pitch) * blocks_h) c.resize(size_t(dst_row_pitch) * blocks_h);
    return check[0].data();
  }();
  std::atomic<uint32_t> next{0};
  const std::function<void(u32)> part = [&](u32) {
    for (uint32_t k; (k = next.fetch_add(1, std::memory_order_relaxed)) < rows_of_tiles;) {
      const uint32_t y = k * kTile, rows = std::min(kTile, blocks_h - y);
      uint8_t *const at = out + size_t(y) * dst_row_pitch;
      LevelSource rest = src;
      rest.y_blocks += y;
      uint32_t done = 0;
      if (rows == kTile) {
        const size_t tile = size_t((src.y_blocks + y) / kTile) * tiles_per_row + src.x_blocks / kTile;
        untile::Row(src.base + ((tile * kTile * kTile) << log2), across, log2, endian, at, dst_row_pitch);
        done = whole;
      }
      if (done == blocks_w) continue;
      rest.x_blocks += done;
      ReadLevel(info, fetch, rest, blocks_w - done, rows, 1, at + (size_t(done) << log2), dst_row_pitch, dst_slice_pitch);
    }
  };
  static const bool helpers = REXCVAR_GET(banjo_renut_untile_helpers);
  if (helpers && bytes >= (512u << 10))
    g_untile_helpers.Run(part);
  else
    part(0);
  if (out != dst) {
    const uint32_t row_bytes = blocks_w * info.host_block_bytes;
    ReadLevel(info, fetch, src, blocks_w, blocks_h, 1, check[1].data(), dst_row_pitch, dst_slice_pitch);
    untile::Compared(out, check[1].data(), row_bytes, blocks_h, dst_row_pitch, log2, endian);
    for (uint32_t y = 0; y < blocks_h; ++y)
      std::memcpy(dst + size_t(y) * dst_row_pitch, out + size_t(y) * dst_row_pitch, row_bytes);
  }
  untile::End(begin, bytes, 1, g_frame);
}

}  // namespace
}  // namespace renut::gpu
