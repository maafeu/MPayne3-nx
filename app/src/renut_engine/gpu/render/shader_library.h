/**
 * @file    gpu/render/shader_library.h
 * @brief   The XenosRecomp shader cache at runtime, and capture of shaders it lacks.
 */
#pragma once

#include <cstdint>
#include <memory>

#include <plume_render_interface.h>

#include "shader_cache.h"

namespace renut::gpu {

// XXH3_64 of a whole guest shader container (virtual + physical), the key the
// cache and tools/dump_shaders.py use.
uint64_t HashShaderContainer(const uint8_t *container);

const ShaderCacheEntry *FindShaderEntry(uint64_t hash);

// MPayne3-nx (2026-12-17, mp3_checker_shaders.cpp): marks the shaders that draw or blend a checker of real pixels, and the
// scale such a draw's pixel position is divided by: the host's own pixels.
void MarkCheckerShaders(ShaderCacheEntry *entries, size_t count);
inline float PixelScaleOf(const ShaderCacheEntry *ps_entry, float factor) {
  return ps_entry && (ps_entry->shaderFlags & kShaderFlagPixelChecker) && factor != 1.0f ? 0x1.fffffep-1f : factor;
}
// The draw's scale, after its texture words. For the pass that mixes the checker (kShaderFlagPixelBlend) also the word of
// fetch constant 6 (the picture) with scale code 0, so that "one texel to the right" is one real pixel: the pass's
// points lie at (1 - scale) / 2 of a pixel from the pixel's edge, from where a guest texel (0.6 of a pixel at 432 lines)
// stays in the same pixel. The word is put back at the next draw if that kept it. 'set' is draw.cpp's SetShared.
inline uint32_t g_blend_word[2] = {0, 0};  // as it was, as the pass had it (0: nothing to put back)
template <typename Shared, typename Set>
inline void SetPixelScale(Shared &sc, const ShaderCacheEntry *ps_entry, float factor, Set &&set) {
  uint32_t &word = sc.texture_indices[0][6];
  if (g_blend_word[0]) [[unlikely]] {
    if (word == g_blend_word[1])
      set(word, g_blend_word[0]);
    g_blend_word[0] = 0;
  }
  set(sc.resolution_scale, PixelScaleOf(ps_entry, factor));
  if (ps_entry && (ps_entry->shaderFlags & 12u) == (kShaderFlagPixelChecker | kShaderFlagPixelBlend)) [[unlikely]] {
    const uint32_t was = word, now = was & ~(7u << 26);  // kResolutionScaleShift
    if (was != now) {
      set(word, now);
      g_blend_word[0] = was;
      g_blend_word[1] = now;
    }
  }
}

// banjo-nx (2026-10-22): the vertex inputs and literals an entry's offsets index: the build's own arrays
// (g_shaderVertexInputs, g_shaderLiterals), or on deko3d with the installer's package next to the NRO the table
// merged with that package's (banjo_renut_deko3d.h InstalledShaderTable). Set before FindShaderEntry returns an entry.
extern const ShaderVertexInput *g_activeShaderVertexInputs;
extern const ShaderLiteral *g_activeShaderLiterals;

// Builds the active backend's shader from a cache entry (decompressing the
// cache on first use). nullptr on failure.
std::unique_ptr<plume::RenderShader> CreateCachedShader(plume::RenderDevice *device,
                                                        const ShaderCacheEntry &entry);

// For a shader FindShaderEntry did not find (the game compiles a few at
// runtime, which no dump of its files has): writes its container to the
// capture directory (renut_shader_capture_dir), named as tools/dump_shaders.py
// names them, and logs it. The next build copies the captures into the shader
// dump directory and recompiles them into the cache. Once per hash.
void CaptureMissingShader(const uint8_t *container, bool pixel_shader, uint64_t hash);

// For the memory report: the decompressed shader cache kept in memory.
uint64_t ShaderCacheHostBytes();

// banjo-nx (banjo_gpu_bool_spec): the bools whose specialization constants (SpecId 1000 + N) the shader's SPIR-V
// declares, bit N of mask (8 words). All zero on D3D12, for a shader without, or one not in the cache.
void ShaderBoolSpecMask(const ShaderCacheEntry &entry, uint32_t mask[8]);

// MPayne3-nx (2026-12-28, mp3_checker_shaders.cpp): the passes that mix the checker together with the fog have
// kShaderFlagPixelBlend alone. They take the pixel's place from the texture coordinate and the picture's size, c41 (width,
// height, 1 / width, 1 / height): such a draw's pixel constants with that size in the picture's real pixels. A copy of all
// the registers, outside the replay's tracking (replay 0), so the next draw compares or pushes every group it reads; one
// such draw a frame. Any other draw's are returned as they are. A call with no branch around it, so that draw.cpp's
// functions keep the control flow their profile was made with. Constants, Record, Scale: draw.cpp's FloatConstants,
// ShaderRecord and RenderScale.
template <typename Constants, typename Record, typename Scale>
[[gnu::noinline]] Constants PixelGridConstants(const Constants &constants, const Record *ps, const Scale &scale) noexcept {
  if (!ps || !ps->entry ||
      (ps->entry->shaderFlags & (kShaderFlagPixelChecker | kShaderFlagPixelBlend)) != kShaderFlagPixelBlend ||
      scale.Factor() == 1.0f) [[likely]]
    return constants;
  constexpr uint32_t kRegister = 41;
  alignas(64) static thread_local uint8_t copy[256 * 16];
  for (uint32_t r = 0; r < 256; ++r)
    __builtin_memcpy(copy + r * 16, constants.Register(r), 16);
  uint32_t words[4];
  float size[4];
  __builtin_memcpy(words, copy + kRegister * 16, sizeof(words));
  for (uint32_t &w : words)
    w = __builtin_bswap32(w);  // the guest's big-endian words
  __builtin_memcpy(size, words, sizeof(size));
  if (!(size[0] >= 1.0f && size[0] <= 8192.0f && size[1] >= 1.0f && size[1] <= 8192.0f))
    return constants;
  for (int i = 0; i < 2; ++i) {
    size[i] = float(scale.Size(uint32_t(size[i])));
    size[i + 2] = 1.0f / size[i];
  }
  __builtin_memcpy(words, size, sizeof(words));
  for (uint32_t &w : words)
    w = __builtin_bswap32(w);
  __builtin_memcpy(copy + kRegister * 16, words, sizeof(words));
  Constants out;
  out.state = copy;
  return out;
}

} // namespace renut::gpu
