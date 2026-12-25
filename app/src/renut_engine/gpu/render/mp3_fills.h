// MPayne3-nx (2026-12-16): app/src/mpayne3_fills.cpp. Declarations only: an inline function here would change the numbers
// GCC's trained profile knows the including files' functions by.
#pragma once

#include <cstddef>
#include <cstdint>

namespace renut::gpu {
struct HostVertexElement;
}

namespace plume {
// Set round a createBuffer whose memory only the CPU fills before the GPU reads it: the block is not zeroed first.
extern constinit thread_local bool g_raw_upload_block;
}

namespace mpayne3::fills {
// mpayne3_raw_upload_blocks.
bool RawUploads();
// ConvertVertices (vertex_format.h), a large range in pieces with the guest's bytes asked for ahead (mpayne3_fill_ahead).
void Convert(const renut::gpu::HostVertexElement* elements, uint32_t element_count, uint32_t host_stride,
             const uint8_t* guest, uint32_t guest_stride, uint32_t vertex_count, uint32_t endian, uint8_t* host);
// How far ahead (bytes) the index loops ask for the guest's indices; 0 with the key off.
extern size_t g_index_ahead;
}  // namespace mpayne3::fills
