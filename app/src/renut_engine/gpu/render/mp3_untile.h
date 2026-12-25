// MPayne3-nx (2026-12-16): app/src/mpayne3_untile.cpp. Declarations only (an include of functions would renumber
// textures.cpp's, which GCC's trained profile knows by their number).
#pragma once

#include <cstdint>

namespace mpayne3::untile {
bool On(uint32_t log2);
bool Verify();
void Row(const uint8_t* in, uint32_t tiles, uint32_t log2, uint32_t endian, uint8_t* out, uint32_t pitch);
uint64_t Begin();
void End(uint64_t begin, uint64_t bytes, int kind, uint64_t frame);
void Compared(const uint8_t* a, const uint8_t* b, uint32_t row_bytes, uint32_t rows, uint32_t pitch, uint32_t log2,
              uint32_t endian);
}  // namespace mpayne3::untile
