// MPayne3-nx (2026-12-16): the render thread's copies of a new scene's first frame (timing only: the same bytes).
//
// The sampler on the render thread alone, 1 ms apart (run R46 s19, the airport's first frame, some 190 ms of work):
// 35 ms were vertex conversions and 20 ms index loops, most of it waiting for guest memory no cache held; 40 ms went into
// zeroing new memory blocks and flushing the zeros, a third of that for the upload ring and the vertex copies, whose
// every byte the CPU writes before the GPU reads it (both hand the same memory out again and again without zeroing it).
//
// mpayne3_fill_ahead (false: run R47, 8 % slower a KB on the console than in one go): a vertex range of 4 KB or more is converted 2 KB of guest data at a time, the piece after the
// next asked for meanwhile; the 16-bit index loop asks for its indices 384 bytes ahead.
// mpayne3_raw_upload_blocks (true): those two kinds of blocks keep what was in their memory, but for the 64 KB at their
// start (a shader may read a little in front of a window: kChunkGuard), and their lines are flushed once, not twice.
// mpayne3_fill_verify (false): every range converted in pieces is also converted in one go and compared.
#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <cstring>
#include <vector>

#if defined(__SWITCH__)
#include <switch.h>
#else
#include <chrono>
#endif

#include "renut_engine/gpu/render/mp3_fills.h"

namespace renut::gpu {
void ConvertVertices(const HostVertexElement* elements, uint32_t element_count, uint32_t host_stride,
                     const uint8_t* guest, uint32_t guest_stride, uint32_t vertex_count, uint32_t endian,
                     uint8_t* host);  // vertex_format.h
}

REXCVAR_DEFINE_BOOL(mpayne3_fill_ahead, false, "MPayne3",
                    "Vertex and index data read from guest memory is asked for ahead (timing only: "
                    "app/src/mpayne3_fills.cpp)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_raw_upload_blocks, true, "MPayne3",
                    "New blocks of the upload ring and the vertex copies are not zeroed: the CPU writes all that the GPU "
                    "reads there (timing only)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mpayne3_fill_verify, false, "MPayne3",
                    "Each vertex range converted in pieces is also converted in one go and compared (a check, slow)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace plume {
constinit thread_local bool g_raw_upload_block = false;
}

namespace mpayne3::fills {

size_t g_index_ahead = 384;

namespace {

constexpr size_t kPiece = 2048, kLarge = 4096;

uint64_t NowNs() {
#if defined(__SWITCH__)
  return armTicksToNs(armGetSystemTick());
#else
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
#endif
}

inline void Ask(const uint8_t* p, size_t bytes) {
  for (size_t i = 0; i < bytes; i += 64) {
#if defined(__aarch64__)
    __asm__ __volatile__("prfm pldl1keep, [%0]" ::"r"(p + i));
#else
    __builtin_prefetch(p + i);
#endif
  }
}

// The render thread's own.
struct Totals {
  uint64_t bytes = 0, ns = 0, ranges = 0, lines = 0, logged_at = 0, compared = 0, differ = 0;
} g_t;

void Report(uint64_t now) {
  if (g_t.lines >= 12 || now - g_t.logged_at < 60'000'000'000ull) return;
  if (g_t.logged_at) {
    ++g_t.lines;
    REXLOG_INFO("[mpayne3_fills] vertex ranges of 4 KB or more so far: {} of {:.1f} MB, {} ns a KB ({})", g_t.ranges,
                double(g_t.bytes) / 1048576.0, g_t.bytes ? g_t.ns * 1024 / g_t.bytes : 0,
                REXCVAR_GET(mpayne3_fill_ahead) ? "asked for ahead" : "in one go");
  }
  g_t.logged_at = now;
}

}  // namespace

bool RawUploads() {
  static const bool on = REXCVAR_GET(mpayne3_raw_upload_blocks);
  return on;
}

void Convert(const renut::gpu::HostVertexElement* elements, uint32_t element_count, uint32_t host_stride,
             const uint8_t* guest, uint32_t guest_stride, uint32_t vertex_count, uint32_t endian, uint8_t* host) {
  static const bool on = [] {
    const bool ahead = REXCVAR_GET(mpayne3_fill_ahead);
    if (!ahead) g_index_ahead = 0;
    return ahead;
  }();
  const size_t bytes = size_t(vertex_count) * guest_stride;
  if (bytes < kLarge) {
    renut::gpu::ConvertVertices(elements, element_count, host_stride, guest, guest_stride, vertex_count, endian, host);
    return;
  }
  const uint64_t start = NowNs();
  if (!on) {
    renut::gpu::ConvertVertices(elements, element_count, host_stride, guest, guest_stride, vertex_count, endian, host);
  } else {
    const uint32_t piece = std::max<uint32_t>(1, uint32_t(kPiece / guest_stride));
    const size_t step = size_t(piece) * guest_stride;
    Ask(guest, std::min(bytes, 2 * step));
    for (uint32_t first = 0; first < vertex_count; first += piece) {
      const size_t at = size_t(first) * guest_stride, ahead = at + 2 * step;
      if (ahead < bytes) Ask(guest + ahead, std::min(step, bytes - ahead));
      renut::gpu::ConvertVertices(elements, element_count, host_stride, guest + at, guest_stride,
                                  std::min(piece, vertex_count - first), endian, host + size_t(first) * host_stride);
    }
  }
  const uint64_t now = NowNs();
  g_t.bytes += bytes;
  g_t.ns += now - start;
  ++g_t.ranges;
  static const bool verify = REXCVAR_GET(mpayne3_fill_verify);
  if (verify && on) [[unlikely]] {
    static std::vector<uint8_t> whole;
    whole.resize(size_t(vertex_count) * host_stride);
    // Bytes of a host vertex no element covers are left as they were by neither way: start from the same ones.
    renut::gpu::ConvertVertices(elements, element_count, host_stride, guest, guest_stride, vertex_count, endian,
                                whole.data());
    if (std::memcmp(whole.data(), host, whole.size()) != 0 && ++g_t.differ <= 16)
      REXLOG_ERROR("[mpayne3_fills] DIFFERS: {} vertices of {} bytes (host {}, endian {}, {} elements)", vertex_count,
                   guest_stride, host_stride, endian, element_count);
    if ((++g_t.compared & (g_t.compared - 1)) == 0)
      REXLOG_INFO("[mpayne3_fills] compared {} ranges: {} differ", g_t.compared, g_t.differ);
  }
  Report(now);
}

}  // namespace mpayne3::fills
