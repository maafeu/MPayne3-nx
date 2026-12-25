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
  if (ps_entry && (ps_entry->shaderFlags & kShaderFlagPixelBlend)) [[unlikely]] {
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

} // namespace renut::gpu
