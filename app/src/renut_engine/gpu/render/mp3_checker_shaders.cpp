// MPayne3-nx (2026-12-17): the shaders that draw a checker of real pixels.
//
// Max Payne 3 draws hair and stubble as two layers in one target: the pixels with an even x + y hold one, the odd ones
// the other (31 pixel shaders, "HardAlphaBlend"), and a pass after the lighting (9BD830A72AB69DA6) blends each such pixel
// with its neighbour on the right by the same test. The shaders get the pixel position in the guest's pixels, so
// below 720 lines a host pixel's x + y was no whole number: the test gave stripes in place of a checker and the blend
// took the same layer twice, which showed as diagonal lines on every head (the police station, at 432 lines).
//
// Three more (7778C8A1ADCD98E2, C68F96229A2D9E0B, D25EBFDA2981231E: the sun's shadow from the depth buffer) turn their
// shadow samples by a pattern of real pixels and read the position for nothing else.
//
// These 35 shaders read the position for that only (each one's use of the register was checked in the translator's
// output), so their draws get the scale "1": the host's own pixels, whole numbers again, and the pattern the blend
// expects. The value is the float just below 1, not 1: the same patterns (dividing by it moves a position up by less than
// a thousandth), but the draws keep the pipelines they had (a scale of exactly 1 also selects the "onex" variants,
// which the shader caches do not hold for them). Nothing changes at 720 lines. The shaders that also make a texture
// coordinate from the position (eight, with a 4 x 4 pattern for light shafts and shadows) keep the guest's pixels.
// The pass that blends also needs its "one texel to the right" to be one real pixel: SetPixelScale (shader_library.h).
//
// 2026-12-28 (the first public problem report): most scenes never draw 9BD830A72AB69DA6. Eight more passes of the game's
// postfx.fxc add the fog and mix the checker in one go (kGridShaders), and they take both the test and the neighbour from
// the texture coordinate and c41, the picture's size (1280 x 720): floor(u * 1280) + floor(v * 720), and u + 1 / 1280.
// Below 480 lines that neighbour is the pixel itself, so nothing was mixed (a fine, even checker); from 480 to 720 lines
// it is the right one, but the test is wrong at half the pixels: hair, blood pools (projtex_static_blood), fences and
// some cloth full of small squares. Their draws get c41 in the picture's real pixels (PixelGridConstants, shader_library.h);
// the eight use it for nothing else.
#include <algorithm>
#include <iterator>

#include "shader_library.h"

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(mpayne3_checker_pixels, true, "MPayne3",
                    "Hair and stubble, which the game draws as a checker of two layers and blends afterwards, use the "
                    "picture's real pixels below 720 lines too. false: stripes on the heads, as before 2026-12-17")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace renut::gpu {
namespace {
constexpr uint64_t kCheckerShaders[] = {
    0x029B8AAB83625B3Dull, 0x0A287B09E5EEBCF7ull, 0x18630C27C8FE98B9ull, 0x1AABD6E5BF2FB901ull,
    0x284810E94E26A961ull, 0x3B28946BD0E12427ull, 0x46DD6815448B3A7Bull, 0x5C059CF1F9994D99ull,
    0x5C5D4E25AF17E7A7ull, 0x5C823A6C18C689BFull, 0x653D3E870CA6C79Dull, 0x74230E8EF1A5AAE3ull,
    0x7778C8A1ADCD98E2ull, 0x7FE95477A2675688ull, 0x80928D6CCBD10D08ull, 0x92C1455410C3DDABull,
    0x93A17405CFEF40DDull, 0x95D36B58C5F33A7Bull, 0x9BD830A72AB69DA6ull, 0xA77D2EF589F066BCull,
    0xAA0F1D40D3D00898ull, 0xAA2AC96A5166EDF7ull, 0xB05E16890FF627D8ull, 0xB1E7F0B853DE83FAull,
    0xB3B59D020FFCADE1ull, 0xB5E50112977F54CCull, 0xC14F11160124EDB8ull, 0xC68F96229A2D9E0Bull,
    0xCC4971191A0B6327ull, 0xD25EBFDA2981231Eull, 0xD40A9E2612E6D1D8ull, 0xDDB4C316E9C35EF4ull,
    0xDE712DC4B84F12C7ull, 0xF6841ECC696136D0ull, 0xF7EC8F74F365DA73ull,
};
constexpr uint64_t kGridShaders[] = {
    0x3C702FFDE590CD96ull, 0x59C0835225D00A85ull, 0x6897C9A4C766629Bull, 0x717265B1DD0684F9ull,
    0x828C81FFD18769ABull, 0x9F5A5FA52B5DDE6Eull, 0xC36095B91A0D269Cull, 0xDFBA4A0DCA0093ABull,
};
}  // namespace

void MarkCheckerShaders(ShaderCacheEntry *entries, size_t count) {
  if (!REXCVAR_GET(mpayne3_checker_pixels))
    return;
  for (size_t i = 0; i < count; ++i) {
    if (std::binary_search(std::begin(kGridShaders), std::end(kGridShaders), entries[i].hash))
      entries[i].shaderFlags |= kShaderFlagPixelBlend;
    if (std::binary_search(std::begin(kCheckerShaders), std::end(kCheckerShaders), entries[i].hash))
      entries[i].shaderFlags |= kShaderFlagPixelChecker | (entries[i].hash == 0x9BD830A72AB69DA6ull ? kShaderFlagPixelBlend : 0);
  }
}

}  // namespace renut::gpu
