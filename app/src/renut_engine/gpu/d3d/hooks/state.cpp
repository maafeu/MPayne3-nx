/**
 * @file    gpu/d3d/hooks/state.cpp
 * @brief   N&B's D3D state calls, hooked with the native ports (d3d_native.h).
 *
 * The render and sampler state setters are the ones N&B's state tables name
 * (D3D::InitializeApiState puts them into every device's dispatch table,
 * which the game's inline SetRenderState / SetSamplerState call through).
 * The rest are D3DDevice_Set* and the CDevice internals that write the ring.
 */
#include "renut_engine/gpu/ssasr_host50.h"  // ssasr-nx (2026-11-26, batch 4)
#include <rex/latched_switch.h>  // port 459
#include <cstring>

#include <rex/hook.h>

#include "renut_engine/gpu/banjo_renut_select.h"
#include <rex/types.h>
#include <rex/system/xmemory.h>  // MarkStoreCardsAt (Mp3ClearCards)

#include "renut_engine/gpu/d3d/d3d_native.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"  // blur-nx (2026-11-10, port 76; its key 213): OcclusionQueriesOn
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/surfaces.h"  // blur-nx (2026-11-10, port 76; its key 215): NoteSurfaceHeader
#include "renut_engine/gpu/backend/queued.h"  // dmc_devil-nx: FlushDeferredVertices (D3DDevice_EndIndexedVertices_hook)
// Port 395 (Gears-NX): real occlusion queries (renut_occlusion_real)
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/banjo_renut_record.h"  // record::ReportCounter
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/guest/command_buffers.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>  // MPayne3-nx (2026-12-13, mpayne3_diag_constant_loads)
#include <unordered_map>
#include <vector>
#include <plume_render_interface.h>
#if defined(PLUME_DEKO3D)
#include <plume_deko3d.h>
#endif
#include <algorithm>
#include <bit>
#include <chrono>

#include <rex/cvar.h>
#include <rex/kernel/guest_block_hook.h>  // MPayne3-nx (mpayne3_list_no_yield)
#include "renut_engine/gpu/occlusion_count_rule.h"  // port 550 (tested)

// katamari-nx (2026-11-24, the collection screen's columns 2 and 4): the game's viewport and scissor calls as given,
// and what the device holds after each, for a short window.
REXCVAR_DEFINE_INT32(katamari_diag_viewport_log_s, 0, "Katamari/Debug",
                     "Diagnostic: this many seconds after the first SetViewport, log the next "
                     "katamari_diag_viewport_log_count SetViewport / SetScissorRect calls with their arguments and the "
                     "device's viewport and window scissor after each ([vplog]; 0 = off)");
REXCVAR_DEFINE_INT32(katamari_diag_viewport_log_count, 400, "Katamari/Debug",
                     "Diagnostic: how many calls katamari_diag_viewport_log_s logs");
// dmc_devil-nx (527367bb, its D3DDevice_EndVertices_hook; BUGLOG DMC-02): see D3DDevice_EndIndexedVertices_hook.
REXCVAR_DEFINE_BOOL(dmc_end_vertices_flush, true, "Banjo/Enhancements",
                    "dmc_devil-nx: the end of a Begin*Vertices draw (EndIndexedVertices, or XDK 21119's called "
                    "EndVertices, where a port binds the same body) queues the device's deferred draw at once, with "
                    "its vertices and indices as the game has written them, as an ordinary draw is queued at its call "
                    "(on the 360 the inline data is complete in the ring at End). Exact: the device's next hook "
                    "copied the same bytes. "
                    "Inert until a port binds the hook. false: the ring pointer restored only, as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

using namespace renut::gpu;
REXCVAR_DEFINE_BOOL(mpayne3_diag_constants, false, "Banjo/Diagnostics",
                    "MPayne3-nx: log the first draws' device constants, the ring sink's packets between them and the "
                    "first SetVertex/PixelShaderConstantFN calls (the frontend's black lit text, docs/MPayne3-notes.md)");
// MPayne3-nx (2026-12-13, the dark picture at 30 fps: some frames' lighting a twentieth of the others'): the GPU
// constant loads (GpuLoadShaderConstantF4Pointer, hooked below) take their data at the call, where the 360's GPU reads
// it when it runs the packet, after the kick. This keeps a copy of each load's data and compares it with the memory at
// the title device's next kick: a load whose memory changed in between was taken before the game had written it.
// Every 10 s a line with the counts and the register ranges that changed. A diagnostic: nothing it does reaches a draw.
REXCVAR_DEFINE_BOOL(mpayne3_diag_constant_loads, false, "Banjo/Diagnostics",
                    "MPayne3-nx: compare each GPU constant load's data at the call with its memory at the next kick "
                    "(a 10 s \"[mp3 loads]\" line); the picture is not changed")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// MPayne3-nx (2026-12-03, console run P): at 576 lines the game thread is the frame's limit (31.8 ms busy of 32.9), and
// the two constant setters were 6 % of its samples (the recompiled loop: lvlx/lvrx pairs through the context's vector
// registers, a byte swap each way, a card at each 16-byte store).
REXCVAR_DEFINE_BOOL(mpayne3_native_constant_fn, false, "Renut",
                    "MPayne3-nx: D3DDevice_SetVertexShaderConstantFN / SetPixelShaderConstantFN (0x83031448 / "
                    "0x83031520) done natively: the same bytes copied into the device's constant shadow, the same "
                    "pending mask ORed, the same store cards; the recompiled loop's scratch registers (r4-r11, ctr, "
                    "cr6, v59-v63: volatile in the ABI) are left as they were. In-run A/B target 963. false: the "
                    "recompiled functions")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// MPayne3-nx (2026-12-03, console runs P and R): sub_82DAC148, the game's copy of rows of words into a strided buffer,
// was 2.2 % of the game thread's samples (a load, a store and a store card a word).
REXCVAR_DEFINE_BOOL(mpayne3_native_row_copy, false, "Renut",
                    "MPayne3-nx: the game's strided row copy sub_82DAC148 done natively: each row's bytes copied as "
                    "they are (one memcpy a row instead of a recompiled word loop), the same store cards; its scratch "
                    "registers (r3-r11, cr0, cr6, xer: volatile in the ABI) left as they were. In-run A/B target 964. "
                    "false: the recompiled function")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// MPayne3-nx (2026-12-10, run DK_m2's profile, docked fights): the game's D3D thread walks a list (sub_82B7F4F0, called
// per bucket by sub_82B865F0) and yields (NtYieldExecution through sub_82C65A30) before each entry. In the heavy fight
// reports it makes about 3,200 yields a second and 9.4 % of its samples sit in sched_yield under that walk: another
// game thread at 0x3B takes the core at each yield. Timing only: the walk waits for nothing, each entry is done once.
// On since 2026-12-15 (runs NY2 and NY3, in-run A/B 993 at equal draws): where the main thread waits for this thread at
// the frame's end it is worth 0.91 ms a frame (standard error 0.32; the marina and the fire, six sessions, all six
// faster); in the nightclub and s_nyc2 nothing (+0.28, 0.40; +0.10, 0.49).
REXCVAR_DEFINE_BOOL(mpayne3_list_no_yield, true, "Renut",
                    "MPayne3-nx: the D3D thread's list walk sub_82B7F4F0 run without its yield before each entry (the "
                    "same loads, the same two calls per entry; the yield's own scratch registers r3, r10, r11 set as "
                    "it leaves them). Timing only: a yield changes no guest memory. In-run A/B target 993. false: the "
                    "recompiled function")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// MPayne3-nx (2026-12-03, console run T): the marked compare's every miss was D3D's own SetTexture with a NULL texture.
REXCVAR_DEFINE_BOOL(mpayne3_null_texture_marks, true, "Renut",
                    "MPayne3-nx: D3D's SetTexture (0x83036A00, the game's inline wrappers call it) given a NULL texture "
                    "clears the slot's fetch constant type and its texture word with no dirty tag; its two chunks are "
                    "marked for the capture's marked compare (ssasr_renut_host50 #2), which otherwise finds the change "
                    "unmarked and turns itself off for the run (every console run since B4). Exact (the capture "
                    "takes those chunks either way). false: no marks, the compare turns itself off as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {

// Whether this call is in katamari_diag_viewport_log_s's window (game thread only): from that second for 15 s, calls
// that pass 'wanted' (the full-screen ones are thousands a frame), at most katamari_diag_viewport_log_count.
bool ViewportLogOn(bool wanted = true) {
  static const int32_t at = REXCVAR_GET(katamari_diag_viewport_log_s);
  if (at <= 0) [[likely]]
    return false;
  static const auto start = std::chrono::steady_clock::now();
  static int32_t left = REXCVAR_GET(katamari_diag_viewport_log_count);
  const auto since = std::chrono::steady_clock::now() - start;
  if (!wanted || left <= 0 || since < std::chrono::seconds(at) || since > std::chrono::seconds(at + 15))
    return false;
  --left;
  return true;
}

void ViewportLogAfter(const char *what, u32 device) {
  const native::Device d = native::DeviceAt(device);
  if (!d)
    return;
  const auto f = [&](u32 o) { return std::bit_cast<float>(d.W(o)); };
  const u32 tl = d.W(native::off::WindowScissorTL), br = d.W(native::off::WindowScissorBR);
  RGPU_INFO("[vplog]   after {}: viewport {} {} {} {} | scissor rect {} {} {} {} test {} | window {},{} - {},{} | "
            "vport x {} + {} y {} + {}",
            what, f(0x3160), f(0x3164), f(0x3168), f(0x316C), i32(d.W(0x317C)), i32(d.W(0x3180)), i32(d.W(0x3184)),
            i32(d.W(0x3188)), d.W(0x2E48), tl & 0x7FFF, (tl >> 16) & 0x7FFF, br & 0x7FFF, (br >> 16) & 0x7FFF,
            f(0x2908), f(0x290C), f(0x2910), f(0x2914));
}

template <u32 State>
void SetRenderStateHook(u32 device, u32 value) {
  // ssasr-nx (2026-11-26, batch 4 #11): the state's function at compile time; pgr4-nx (A/B 610): the item from the
  // setter line
  const native::SetterHot &h = native::g_setter_hot;
  if (h.on ? h.fixed_states : ::ssasr::host50::On(11)) {
    native::SetRenderStateFixed<State>(native::DeviceAt(device), value);
    return;
  }
  native::SetRenderState(native::DeviceAt(device), State, value);
}

template <u32 State>
void SetSamplerStateHook(u32 device, u32 sampler, u32 value) {
  const native::SetterHot &h = native::g_setter_hot;  // pgr4-nx (A/B 610)
  if (h.on ? h.fixed_samplers : ::ssasr::host50::On(10)) {  // ssasr-nx (2026-11-26, batch 4 #10)
    native::SetSamplerStateFixed<State>(native::DeviceAt(device), sampler, value);
    return;
  }
  native::SetSamplerState(native::DeviceAt(device), sampler, State, value);
}

template <u32 State>
u32 GetRenderStateHook(u32 device) {
  return native::GetRenderState(native::DeviceAt(device), State);
}

template <u32 State>
u32 GetSamplerStateHook(u32 device, u32 sampler) {
  return native::GetSamplerState(native::DeviceAt(device), sampler, State);
}

// The device's AddRef of a resource it hands out (D3DResource_AddRef,
// resource.cpp).
u32 AddRefResource(u32 resource) {
  return native::AddRefResource(resource);
}

// D3DSurface *GetRenderTarget(D3DDevice*, DWORD Index) [0x82636ED0]
u32 D3DDevice_GetRenderTarget_hook(u32 device, u32 index) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d && index < 4 ? d.W(native::off::RenderTargets + index * 4) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DSurface *GetDepthStencilSurface(D3DDevice*) [0x82636F10]
u32 D3DDevice_GetDepthStencilSurface_hook(u32 device) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d ? d.W(native::off::DepthStencil) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DVertexBuffer *GetStreamSource(D3DDevice*, UINT StreamNumber,
//     UINT *pOffsetInBytes, UINT *pStride) [0x82636E40]: the offset is the
// stream's fetch constant address less the buffer's.
u32 D3DDevice_GetStreamSource_hook(u32 device, u32 stream, mapped_u32 offset, mapped_u32 stride) {
  const native::Device d = native::DeviceAt(device);
  if (!d || stream >= 16)
    return 0;
  const u32 buffer = d.W(native::off::StreamSources + stream * 4);
  u32 bytes = 0;
  if (buffer) {
    const u32 fetch = d.W(native::off::TextureFetch + (95 - stream) * 8);
    bytes = fetch - native::GpuAddress(GuestPtr<const be_u32>(buffer)[6]);
    AddRefResource(buffer);
  }
  if (offset)
    *offset = bytes;
  if (stride)
    *stride = u32(d.B(native::off::StreamStrides + stream)) << 2;
  return buffer;
}

// void D3DDevice_GetViewport(D3DDevice*, D3DVIEWPORT9*) [0x82244B18]
void D3DDevice_GetViewport_hook(u32 device, mapped_u32 viewport) {
  const native::Device d = native::DeviceAt(device);
  if (!d || !viewport)
    return;
  for (u32 i = 0; i < 4; ++i)  // fctidz, the low word
    viewport[i] = u32(native::TruncateToI64(d.F(d3d::kDeviceOffsetViewport + i * 4)));  // dmc_devil-nx: d3d.h's (katamari-nx: 0x3170->0x3160)
  viewport[4] = d.W(d3d::kDeviceOffsetViewport + 16);  // min z, 0x3170 (katamari-nx: 0x3180->0x3170)
  viewport[5] = d.W(d3d::kDeviceOffsetViewport + 20);  // max z, 0x3174 (katamari-nx: 0x3184->0x3174)
}

// void D3DDevice_SetClipPlane(D3DDevice*, DWORD Index, const float *pPlane) [0x826370E8]
void D3DDevice_SetClipPlane_hook(u32 device, u32 index, mapped_u32 plane) {
  native::Device d = native::DeviceAt(device);
  if (!d || !plane || index >= 6)
    return;
  for (u32 i = 0; i < 4; ++i)
    d.SetW(0x2820 + index * 16 + i * 4, plane[i]);
  d.Dirty(4, u64(1) << (54 - index));
}

// void D3DDevice_SetVertexFetchConstant(D3DDevice*, UINT VertexFetchRegister,
//     D3DVertexBuffer*, UINT Offset) [0x82637138]: a vertex fetch slot of the
// 3 in a fetch constant, made a vertex fetch constant first.
void D3DDevice_SetVertexFetchConstant_hook(u32 device, u32 reg, u32 vertex_buffer, u32 offset) {
  native::Device d = native::DeviceAt(device);
  const auto *vb = vertex_buffer ? GuestPtr<const be_u32>(vertex_buffer) : nullptr;
  if (!d || !vb || reg > 0x5F)
    return;
  const u32 slot = (0x5F - reg) / 3;
  const u32 part = (0x5F - reg) - slot * 3;
  const u32 constant = native::off::TextureFetch + slot * 24;
  const u32 type = d.W(constant) & 3;
  if (type == 0 || type == 2)
    std::memset(d.bytes + constant, 0, 24);
  d.TouchRange(constant, 24);  // banjo-nx (2026-10-26, banjo_renut_tags)
  d.SetW(constant, native::Insert(d.W(constant), 1, 0, 2));
  d.Dirty(3, u64(1) << (31 - slot));
  d.SetW(constant + part * 8, native::GpuAddress(u32(vb[6]) + offset));
  d.SetW(constant + part * 8 + 4, native::Insert(u32(vb[7]) - offset, 1, 28, 2));
}

// The boolean and integer shader constants (D3DDevice_Set{Vertex,Pixel}
// ShaderConstant{B,I}): bits from 0x2780 (vertex) / 0x2790 (pixel), a word
// of x, y, z bytes each from 0x27A0 / 0x27E0.
void SetShaderConstantsB(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  // pgr4-nx (2026-12-10, the main game thread's host code): each word's bits gathered and set once (SetW's
  // compare-on-set and mark once a word, not once a bool). The same words, the same marks.
  for (u32 i = 0; i < count;) {
    const u32 first = start & 31;
    const u32 n = std::min<u32>(32 - first, count - i);
    u32 mask = 0, bits = 0;
    for (u32 k = 0; k < n; ++k) {
      mask |= 1u << (first + k);
      bits |= (u32(data[i + k]) & 1) << (first + k);
    }
    const u32 word = base + (start >> 5) * 4;
    d.SetW(word, (d.W(word) & ~mask) | bits);
    i += n;
    start += n;
  }
  d.Dirty(4, u64(1) << 56);
}

void SetShaderConstantsI(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i) {
    const u32 x = u32(data[i * 4]) & 0xFF, y = u32(data[i * 4 + 1]) & 0xFF;
    const u32 z = u32(data[i * 4 + 2]) & 0xFF;
    d.SetW(base + (start + i) * 4, (z << 16) | (y << 8) | x);
  }
  d.Dirty(4, u64(1) << 56);
}

// void D3DDevice_SetVertexShaderConstantB(D3DDevice*, UINT StartRegister,
//     const BOOL*, UINT BoolCount) [0x821F0B40], and the others alike.
void D3DDevice_SetVertexShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2780, start, data, count);
}
void D3DDevice_SetPixelShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2790, start, data, count);
}
void D3DDevice_SetVertexShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27A0, start, data, count);
}
void D3DDevice_SetPixelShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27E0, start, data, count);
}

// void D3DDevice_EndIndexedVertices(D3DDevice*) [0x8263ED90]: the inline end
// of BeginIndexedVertices, back to the ring pointer it saved.
// dmc_devil-nx (527367bb): XDK 21119 ends both Begin*Vertices forms with a called D3DDevice_EndVertices (DmC's
// sub_8253A390, "D3DDevice_EndVertices / EndIndexedVertices"); a port at such an XDK binds this body there:
//   BANJO_RENUT_HOOK(sub_<its address>, D3DDevice_EndIndexedVertices_hook);
// The saved ring pointer is d3d.h's kDeviceOffsetVerticesRingEnd (0x3474 here, the literal before), the one
// BeginVertices / BeginIndexedVertices store, so a port's remap of d3d.h moves both.
void D3DDevice_EndIndexedVertices_hook(u32 device) {
  native::Device d = native::DeviceAt(device);
  if (d)
    d.SetW(native::off::Ring, d.W(d3d::kDeviceOffsetVerticesRingEnd));  // katamari-nx: 0x3484->0x3474
  // dmc_devil-nx (dmc_end_vertices_flush): the draw's data is complete here; queued now rather than at the device's
  // next hook (the same bytes: the game writes a Begin*Vertices draw's data only between Begin and End).
  static std::atomic<int8_t> flush_latch{0};  // port 459: latched without a guard
  const bool flush = ::rex::LatchedFlag(flush_latch, [&] { return bool(REXCVAR_GET(dmc_end_vertices_flush)); });
  if (flush && d)
    FlushDeferredVertices(device);
}

// void D3DDevice_SetTexture(D3DDevice*, DWORD Sampler, D3DBaseTexture*,
//     UINT64 PendingMask3) [0x821FE558]; the mask is the sampler's fetch
// constant bit, which the port derives from Sampler.
void D3DDevice_SetTexture_hook(u32 device, u32 sampler, u32 texture) {
  namespace h50 = ::ssasr::host50;
  if (h50::CensusOn()) [[unlikely]] {  // ssasr-nx (2026-11-26, batch 4 #50, #8): its time, and whether it changed anything
    const native::Device d = native::DeviceAt(device);
    const uint64_t before = d ? native::g_touch[d.slot].chunks : 0;
    if (d)
      native::g_touch[d.slot].chunks = 0;
    const uint64_t t0 = h50::Ticks();
    native::SetTexture(d, sampler, texture);
    h50::Add(h50::kTextureTicks, h50::Ticks() - t0);
    h50::Add(h50::kTextureCalls);
    if (d) {
      if (!native::g_touch[d.slot].chunks)
        h50::Add(h50::kTextureSame);
      native::g_touch[d.slot].chunks |= before;
    }
    return;
  }
  native::SetTexture(native::DeviceAt(device), sampler, texture);
}

// void D3DDevice_SetStreamSource(D3DDevice*, UINT StreamNumber, D3DVertexBuffer*,
//     UINT OffsetInBytes, UINT Stride, UINT64 PendingMask3) [0x821F9438]
void D3DDevice_SetStreamSource_hook(u32 device, u32 stream, u32 vertex_buffer, u32 offset,
                                    u32 stride) {
  namespace h50 = ::ssasr::host50;
  if (h50::CensusOn()) [[unlikely]] {  // ssasr-nx (2026-11-26, batch 4 #50, #12)
    const native::Device d = native::DeviceAt(device);
    const uint64_t before = d ? native::g_touch[d.slot].chunks : 0;
    if (d)
      native::g_touch[d.slot].chunks = 0;
    const uint64_t t0 = h50::Ticks();
    native::SetStreamSource(d, stream, vertex_buffer, offset, stride);
    h50::Add(h50::kStreamTicks, h50::Ticks() - t0);
    h50::Add(h50::kStreamCalls);
    if (d) {
      if (!native::g_touch[d.slot].chunks)
        h50::Add(h50::kStreamSame);
      native::g_touch[d.slot].chunks |= before;
    }
    return;
  }
  native::SetStreamSource(native::DeviceAt(device), stream, vertex_buffer, offset, stride);
}

// void D3DDevice_SetIndices(D3DDevice*, D3DIndexBuffer*) [0x821DE438]
void D3DDevice_SetIndices_hook(u32 device, u32 index_buffer) {
  native::SetIndices(native::DeviceAt(device), index_buffer);
}

// void D3DDevice_SetVertexDeclaration(D3DDevice*, D3DVertexDeclaration*) [0x821D5060]
void D3DDevice_SetVertexDeclaration_hook(u32 device, u32 declaration) {
  native::SetVertexDeclaration(native::DeviceAt(device), declaration);
}

// void D3DDevice_SetViewport(D3DDevice*, const D3DVIEWPORT9*) [0x821F2090]
void D3DDevice_SetViewport_hook(u32 device, u32 viewport) {
  static std::atomic<int8_t> vplog_latch{0};  // port 459: latched without a guard
  const bool vplog = ::rex::LatchedFlag(vplog_latch, [&] { return bool(REXCVAR_GET(katamari_diag_viewport_log_s) > 0); });
  const auto *v = vplog ? GuestPtr<const be_u32>(viewport) : nullptr;
  if (v && ViewportLogOn(u32(v[2]) <= 300 || u32(v[3]) <= 300)) [[unlikely]] {
      RGPU_INFO("[vplog] SetViewport(struct {:08X}): {} {} {} {} z {} {}", viewport, u32(v[0]), u32(v[1]), u32(v[2]),
                u32(v[3]), std::bit_cast<float>(u32(v[4])), std::bit_cast<float>(u32(v[5])));
    native::SetViewport(native::DeviceAt(device), viewport);
    ViewportLogAfter("SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), viewport);
}

// void D3D::SetViewport(D3DDevice*, float X, float Y, float Width, float Height,
//     float MinZ, float MaxZ) [0x821F2110]
void D3D_SetViewport_hook(u32 device, float x, float y, float width, float height, float min_z,
                          float max_z) {
  static std::atomic<int8_t> vplog_latch{0};  // port 459: latched without a guard
  const bool vplog = ::rex::LatchedFlag(vplog_latch, [&] { return bool(REXCVAR_GET(katamari_diag_viewport_log_s) > 0); });
  if (vplog && ViewportLogOn(width <= 300.0f || height <= 300.0f)) [[unlikely]] {
    RGPU_INFO("[vplog] D3D::SetViewport(floats): {} {} {} {} z {} {}", x, y, width, height, min_z, max_z);
    native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z, max_z);
    ViewportLogAfter("D3D::SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z, max_z);
}

// void D3DDevice_SetScissorRect(D3DDevice*, const RECT*) [0x821F2368]
void D3DDevice_SetScissorRect_hook(u32 device, mapped_u32 rect) {
  if (!rect)
    return;
  static std::atomic<int8_t> vplog_latch{0};  // port 459: latched without a guard
  const bool vplog = ::rex::LatchedFlag(vplog_latch, [&] { return bool(REXCVAR_GET(katamari_diag_viewport_log_s) > 0); });
  const bool log = vplog && ViewportLogOn(!(u32(rect[0]) == 0 && u32(rect[1]) == 0 &&
                                            ((u32(rect[2]) == 65535 && u32(rect[3]) == 65535) ||
                                             (u32(rect[2]) == 1280 && u32(rect[3]) == 720))));
  if (log) [[unlikely]]
    RGPU_INFO("[vplog] SetScissorRect: {} {} {} {}", i32(u32(rect[0])), i32(u32(rect[1])), i32(u32(rect[2])),
              i32(u32(rect[3])));
  native::SetScissorRect(native::DeviceAt(device), i32(u32(rect[0])), i32(u32(rect[1])),
                         i32(u32(rect[2])), i32(u32(rect[3])));
  if (log) [[unlikely]]
    ViewportLogAfter("SetScissorRect", device);
}

// void D3D::SetSurfaceClip(CDevice*, int, int, int, int) [0x821F2460]: the
// window scissor and per-tile clip packets, nothing else.
void D3D_SetSurfaceClip_hook(u32 /*device*/, u32, u32, u32, u32) {}

// void D3DDevice_SetRenderTarget(D3DDevice*, DWORD Index, D3DSurface*) [0x82248BD0]
void D3DDevice_SetRenderTarget_hook(u32 device, u32 index, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetRenderTarget(native::DeviceAt(device), index, surface);
}

// void D3DDevice_SetDepthStencilSurface(D3DDevice*, D3DSurface*) [0x82248FB0]
void D3DDevice_SetDepthStencilSurface_hook(u32 device, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetDepthStencilSurface(native::DeviceAt(device), surface);
}

// void D3D::SetSurfaceInfo(CDevice*, D3DSurface*) [0x82248F20]
void D3D_SetSurfaceInfo_hook(u32 device, u32 surface) {
  native::SetSurfaceInfo(native::DeviceAt(device), surface);
}

// void D3DDevice_SetPredication(D3DDevice*, DWORD PredicationMask) [0x821F9A48]
void D3DDevice_SetPredication_hook(u32 device, u32 mask) {
  native::SetPredication(native::DeviceAt(device), mask);
}

// void D3DDevice_SetCommandBufferPredication(D3DDevice*, DWORD TilePredication,
//     DWORD RunPredication) [0x826411C0]
void D3DDevice_SetCommandBufferPredication_hook(u32 device, u32 tile_predication,
                                                u32 run_predication) {
  native::SetCommandBufferPredication(native::DeviceAt(device), tile_predication,
                                      run_predication);
}

// void D3DDevice_SetShaderGPRAllocation(D3DDevice*, DWORD Flags,
//     DWORD VertexShaderCount, DWORD PixelShaderCount) [0x821EFD38]
void D3DDevice_SetShaderGPRAllocation_hook(u32 device, u32 flags, u32 vertex_count,
                                           u32 pixel_count) {
  native::SetShaderGPRAllocation(native::DeviceAt(device), flags, vertex_count, pixel_count);
}

// void D3D::CleanupGprAllocationSetup(CDevice*) [0x82637208]
void D3D_CleanupGprAllocationSetup_hook(u32 device) {
  native::CleanupGprAllocationSetup(native::DeviceAt(device));
}

// void D3DDevice_SetScreenExtentQueryMode(D3DDevice*, D3DSCREENEXTENTQUERYMODE)
// [0x826414C0]
void D3DDevice_SetScreenExtentQueryMode_hook(u32 device, u32 mode) {
  native::SetScreenExtentQueryMode(native::DeviceAt(device), mode);
}

// void D3DDevice_UnsetAll(D3DDevice*) [0x82634C10]
void D3DDevice_UnsetAll_hook(u32 device) {
  native::UnsetAll(native::DeviceAt(device));
}

// void D3D::ResetAllState(CDevice*, BOOL) [0x82255C98]
void D3D_ResetAllState_hook(u32 device, u32 /*skip_packets*/) {
  native::ResetAllState(native::DeviceAt(device));
}

// void D3D::InvalidateConstants(D3DDevice*) [0x82634B90]
void D3D_InvalidateConstants_hook(u32 device) {
  native::InvalidateConstants(native::DeviceAt(device));
}

// void D3DDevice_BlockUntilIdle(D3DDevice*) [0x82640010] (IDA: the second
// D3D::InvalidateConstants): waits for the device's current fence (N&B calls
// it before releasing a device).
void D3DDevice_BlockUntilIdle_hook(u32 device) {
  native::InvalidateConstantsAndWait(native::DeviceAt(device));
}

} // namespace

// blur-nx (2026-11-10/11, port 76; its key 213: blur_renut_occlusion_queries): D3DQuery_GetData's answer. Renut runs no
// GPU packets, so the counts an occlusion query waits for never come: under Renut, Issue(END) leaves the sample blocks
// as they were (zeros, then whatever the memory held) and GetData said "not ready" to every query for ever, so whatever
// a game hides by a query was never drawn (Blur's light glows, the tail lights' red glow). AnswerOcclusionQuery, called
// before the game's own GetData runs, writes into every block of an issued occlusion query what the reference's GPU
// writes at the ZPASS event (the SDK's command_processor.cpp, ExecutePacketType3_EVENT_WRITE_ZPD): the block zeroed,
// Total_A and ZPass_A = 1000 samples passed (little-endian, as the GPU writes them), and clears the issue's fence word,
// which GetData compares with the GPU's read pointer: the counts are in.
// The query object as XDK 2.0.11164's GetData reads it (blur-nx, sub_8224CD70; D3DQuery_Issue is sub_8224CAE8, the two
// functions holding the 0xFFFFFEED sentinel): type 9 (occlusion) at +4, issued (bit 0x40) in the byte at +20, the fence
// at +24, up to 30 sample-block pointers from +28 and their number at +148, 64-byte blocks (END counts at +0, BEGIN at
// +32). A game at another XDK checks its own GetData against this before it registers it.
// Not hooked in the base: Beautiful Katamari's XDK 2.0.5632 image links no D3DQuery_Issue / GetData (no instruction or
// data word of it holds 0xFFFFFEED). A game whose image has GetData adds RENUT_D3DQUERY_GETDATA_HOOK(sub_<address>) to
// the hook list below (or calls AnswerOcclusionQuery from a GetData hook of its own), and runs post-codegen again
// (tools/post_codegen.py: direct_calls.py --redo) so GetData's callers go through the hooked entry.
namespace renut::gpu::native {
namespace {
constexpr u32 kQueryFakeSamples = 1000;  // the SDK's query_occlusion_fake_sample_count
u32 QueryBe(const u8 *p) { return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | u32(p[3]); }
void QueryLe(u8 *p, u32 v) {
  p[0] = u8(v);
  p[1] = u8(v >> 8);
  p[2] = u8(v >> 16);
  p[3] = u8(v >> 24);
}
}  // namespace

// blur-nx (2026-11-11, port 76; its key 213): a query block's physical address as the game's GetData forms it from a
// pointer at query +28: (p & 0x1FFFFFFF) + (((p >> 20) + 0x200) & 0x1000), read through the 0xC0000000 mapping. A
// pointer in the 0xE0000000 range (Blur's blocks: E6D8DFC0) is a page further on (the console's 4 KB offset of that
// range). Answers written at the pointer's own page were never read: GetData read the sentinel there and said not ready.
u32 QueryBlockPhysical(u32 p) { return (p & 0x1FFFFFFFu) + ((((p >> 20) + 0x200u) & 0x1000u)); }

// Port 395 (Gears-NX, StevensND/Gears-NX 1.0.0, 2026-11-20; renut_occlusion_real, off): real occlusion queries. A game
// that culls by occlusion queries (Gears' UE3 culls nearly everything it draws by them) read "1000 samples passed" for
// every one, so nothing behind a wall was ever culled. With this on (deko3d), the game's D3DQuery_Issue (a port's
// RENUT_D3DQUERY_ISSUE_HOOK) puts a samples-passed report of the GPU (DkCounter_SamplesPassed) into the render
// thread's stream at BEGIN and END, in order with the draws, into a ring of report pairs; AnswerOcclusionQuery (the
// port's RENUT_D3DQUERY_GETDATA_HOOK, blur_renut_occlusion_queries on) answers END minus BEGIN once the GPU has written
// both (each report's timestamp word, zeroed when its pair is handed out, no longer 0), and 1000 until then, as before:
// never a wait (UE3 spins on GetData until it is ready, so a query the GPU has not run yet reads visible instead of
// stalling the game on the GPU). Gears' console: 442,000 -> 317,000-335,000 draws a 10 s, GPU 28.5 -> 24.1 ms, render
// thread 23.2 -> 16.4 ms, 23 -> 26-27 fps; a picture change only in that culled primitives are not drawn, as on the 360.
// The query object's layout (the type at +4, the issued state, the fence, the blocks and their count) is the XDK's:
// this file's is Blur's XDK; Gears' 2.0.3529 had to change AnswerOcclusionQuery's offsets (its docs/gears-notes.md).
REXCVAR_DEFINE_BOOL(renut_occlusion_real, false, "Banjo/Renut",
                    "deko3d, with blur_renut_occlusion_queries and a port's D3DQuery_Issue and GetData hooks: occlusion "
                    "queries answered with the GPU's real count of samples passed when it is in by the time the game "
                    "asks (visible until then): primitives behind walls culled as on the 360 (Gears-NX: 23 -> 26-27 "
                    "fps). false: every query reads 1000 samples passed, as before")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {
constexpr u32 kOcclusionPairs = 4096;  // ~100 queries a frame: a pair is handed out again ~40 frames later
// Port 550 (fnxf_xiii-2, renut_edram_stencil): report pairs of the renderer's own draws inside an open query, after the
// query pairs in the same pool (OcclusionExcludeBeginLocked); a query pair keeps up to kExclusionsPerPair of them.
constexpr u32 kExcludePairs = 64, kExclusionsPerPair = 4;
std::unique_ptr<plume::RenderQueryPool> g_occlusion_pool;           // render thread
std::atomic<const volatile uint64_t *> g_occlusion_words{nullptr};  // its memory (CPU uncached), 2 words a report
std::atomic<bool> g_occlusion_pool_asked{false};
std::mutex g_occlusion_mutex;
struct OcclusionPair {
  u32 pair = 0;
  bool ended = false;
  // pgr3-nx (2026-12-01, OcclusionLatest): the ended pairs this query object had before, newest first. A game that
  // issues the same query every frame and reads it before issuing it again (PGR3's sun glare) would never find its
  // newest pair in: under Renut the render thread and the GPU run a frame or two behind the game.
  u32 older[3] = {};
  u32 older_count = 0;
  uint64_t begun_ns = 0;  // pgr3-nx: when the newest pair's BEGIN was issued (steady clock), for OcclusionLatest
};
std::unordered_map<u32, OcclusionPair> g_occlusion_queries;  // by query object; g_occlusion_mutex
u32 g_occlusion_next = 0;
std::atomic<uint64_t> g_occlusion_counts[4];  // answered with a count above 0, with 0, not in yet, without a pair
// pgr3-nx (2026-12-01): host samples per guest sample of each pair's draws (the render thread's
// g_occlusion_draw_ratio at its END; 0: no draw between, taken as 1).
std::atomic<float> g_occlusion_ratio[kOcclusionPairs];
// Port 550: each query pair's exclusions (the renderer's own draws while it was open: indices into the exclusion pairs);
// g_occlusion_mutex. Render thread: the open pair and the next exclusion pair.
struct OcclusionExclusions {
  u32 slot[kExclusionsPerPair] = {};
  u32 count = 0;
};
OcclusionExclusions g_occlusion_excl[kOcclusionPairs];
u32 g_occlusion_open_pair = UINT32_MAX;
u32 g_occlusion_excl_next = 0;
int32_t g_occlusion_excl_pending = -1;  // the exclusion pair begun and not ended (-1: none)
}  // namespace
bool g_occlusion_query_open = false;  // render thread: between a BEGIN and its END (draw.cpp keeps such draws)
float g_occlusion_draw_ratio = 0.0f;  // render thread: render/draw.cpp's BindTargets, inside a query (pgr3-nx)

bool RealOcclusionOn() {
#if defined(PLUME_DEKO3D)
  static const bool on = REXCVAR_GET(renut_occlusion_real) && IsDeko3D() && banjo::renut_gpu::OcclusionQueriesOn();
  return on;
#else
  return false;
#endif
}

namespace {
void OcclusionReportLocked(u32 index) {
#if defined(PLUME_DEKO3D)
  VideoState &s = State();
  // Through the record wrapper: with the deko3d command stage (port 251) the list is the stage's proxy (plume's own call
  // on it aborted deko3d at the first query in Gears-NX).
  if (s.command_list && g_occlusion_pool)
    banjo::renut_gpu::record::ReportCounter(s.command_list, g_occlusion_pool.get(), index, 2);  // DkCounter_SamplesPassed
#else
  (void)index;
#endif
}
}  // namespace

// D3DQuery_Issue(query, flags), on the game's thread, after the game's own: BEGIN (flags bit 2) hands the query a pair
// and queues its first report, END (bit 1) its second; the draws between went into the stream in between (the deferred
// Begin*Vertices ones are flushed first).
void NoteOcclusionIssue(u32 query, u32 flags) {
  if (!RealOcclusionOn())
    return;
  const u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(flags & 3))
    return;
  const u32 device_va = QueryBe(q);
  if (IsRecordingCommandBuffer(device_va))
    return;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  if (!words) {
    if (!g_occlusion_pool_asked.exchange(true)) {
      render_thread::Queue([] {
        VideoState &s = State();
        g_occlusion_pool = s.device ? s.device->createQueryPool((kOcclusionPairs + kExcludePairs) * 2) : nullptr;
#if defined(PLUME_DEKO3D)
        if (g_occlusion_pool)
          g_occlusion_words.store(plume::Deko3DQueryPoolWords(g_occlusion_pool.get()), std::memory_order_release);
#endif
        RGPU_INFO("[renut] occlusion queries: a ring of {} report pairs {} (renut_occlusion_real)", kOcclusionPairs,
                  g_occlusion_pool ? "made" : "NOT made");
      });
    }
    return;
  }
  FlushDeferredVertices(device_va);
  u32 index;
  {
    std::lock_guard lock(g_occlusion_mutex);
    if (flags & 2) {  // BEGIN
      const u32 pair = g_occlusion_next++ % kOcclusionPairs;
      auto *w = const_cast<uint64_t *>(words) + size_t(pair) * 4;  // both reports' value and timestamp words
      w[0] = w[1] = w[2] = w[3] = 0;
      OcclusionPair next{pair, false};
      next.begun_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch()).count());
      // pgr3-nx (2026-12-01): the query's earlier pairs kept, newest first (OcclusionLatest); OcclusionSamples (Gears)
      // reads only the newest, as before.
      if (const auto it = g_occlusion_queries.find(query); it != g_occlusion_queries.end()) {
        const OcclusionPair &was = it->second;
        if (was.ended)
          next.older[next.older_count++] = was.pair;
        for (u32 i = 0; i < was.older_count && next.older_count < 3; ++i)
          next.older[next.older_count++] = was.older[i];
      }
      g_occlusion_queries[query] = next;
      g_occlusion_excl[pair].count = 0;  // port 550: the pair's exclusions start again
      index = pair * 2;
    } else {  // END
      const auto it = g_occlusion_queries.find(query);
      if (it == g_occlusion_queries.end() || it->second.ended)
        return;
      it->second.ended = true;
      index = it->second.pair * 2 + 1;
    }
  }
  const bool begin = (flags & 2) != 0;
  render_thread::Queue([index, begin] {
    OcclusionReportLocked(index);
    // pgr3-nx (2026-12-01): the units of the pair's count, from the targets its draws went to (BindTargets).
    if (begin)
      g_occlusion_draw_ratio = 0.0f;
    else
      g_occlusion_ratio[index / 2].store(g_occlusion_draw_ratio, std::memory_order_release);
    g_occlusion_query_open = begin;
    g_occlusion_open_pair = begin ? index / 2 : UINT32_MAX;  // port 550: the pair the renderer's own draws are taken off
  });
}

// Port 550 (fnxf_xiii-2, renut_edram_stencil; gpu/occlusion_count_rule.h): the renderer's own samples inside a query
// pair (its exclusions' report pairs); false while any of them is not written yet.
bool PairOwnSamples(u32 pair, const volatile uint64_t *words, uint64_t &own) {
  own = 0;
  OcclusionExclusions excl;
  {
    std::lock_guard lock(g_occlusion_mutex);
    excl = g_occlusion_excl[pair % kOcclusionPairs];
  }
  for (u32 i = 0; i < excl.count && i < kExclusionsPerPair; ++i) {
    const volatile uint64_t *w = words + size_t(kOcclusionPairs + excl.slot[i] % kExcludePairs) * 4;
    if (!w[1] || !w[3])
      return false;
    own += OcclusionOwnSamples(w[0], w[2]);
  }
  return true;
}

// Port 550 (renut_edram_stencil, render/draw.cpp EdramStencilFromColourLocked): render thread, State().mutex held. The
// renderer's own draws between these two, while a game query is open, are kept out of its count: a pair of reports of
// their own around them, taken off the query's when it is answered. Nothing while no query is open.
void OcclusionExcludeBeginLocked() {
  g_occlusion_excl_pending = -1;
  if (!RealOcclusionOn() || !g_occlusion_query_open || g_occlusion_open_pair >= kOcclusionPairs)
    return;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  if (!words)
    return;
  const u32 e = g_occlusion_excl_next++ % kExcludePairs;
  auto *w = const_cast<uint64_t *>(words) + size_t(kOcclusionPairs + e) * 4;
  w[0] = w[1] = w[2] = w[3] = 0;
  OcclusionReportLocked((kOcclusionPairs + e) * 2);
  g_occlusion_excl_pending = int32_t(e);
}

void OcclusionExcludeEndLocked() {
  if (g_occlusion_excl_pending < 0)
    return;
  const u32 e = u32(g_occlusion_excl_pending);
  g_occlusion_excl_pending = -1;
  OcclusionReportLocked((kOcclusionPairs + e) * 2 + 1);
  if (g_occlusion_open_pair >= kOcclusionPairs)
    return;
  std::lock_guard lock(g_occlusion_mutex);
  OcclusionExclusions &x = g_occlusion_excl[g_occlusion_open_pair];
  if (x.count < kExclusionsPerPair) {
    x.slot[x.count++] = e;
  } else {
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
      RGPU_INFO("[renut] occlusion queries: more than {} renderer draws in one query: the rest counted as the game's "
                "(renut_edram_stencil)", kExclusionsPerPair);
  }
}

// pgr3-nx (2026-12-01, the user: "please fix the sun glare"; renut_occlusion_real): the newest of a query object's
// pairs (its last BEGIN / END, then up to three before it) that the GPU has written both reports of, its count in
// guest samples (divided by g_occlusion_ratio: the render scale squared and the host's samples per pixel over the
// guest's). Unlike OcclusionSamples (Gears: the newest pair or visible), a game reading a query each frame before it
// issues it again gets a count a frame or two old.
// The answer (d3d_native.h OcclusionAnswer): kOcclusionIn with the count; kOcclusionPending while the query was issued
// under a second ago and no pair is in (a GetData hook answers "not ready", S_FALSE, as the console's D3D does while its
// GPU has not written the counts); kOcclusionNever for a query never issued (the console's GetData then sums blocks
// holding no counts: S_OK, 0 samples; PGR3's glare issues a query only after a GetData that said S_OK, so answering
// S_FALSE there stopped every glare query for good: Ryujinx run ryuglare4); kOcclusionStale when it has been pending
// for a second (a GPU that writes no reports: the hook answers as without real queries); kOcclusionOff.
int OcclusionLatest(u32 query, u32 &samples) {
  if (!RealOcclusionOn())
    return kOcclusionOff;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  if (!words)
    return kOcclusionNever;  // the pool is being made: its first query is issued after this answer
  u32 pairs[4];
  u32 count = 0;
  bool known = false;
  uint64_t begun_ns = 0;
  {
    std::lock_guard lock(g_occlusion_mutex);
    const auto it = g_occlusion_queries.find(query);
    if (it != g_occlusion_queries.end()) {
      known = true;
      begun_ns = it->second.begun_ns;
      if (it->second.ended)
        pairs[count++] = it->second.pair;
      for (u32 i = 0; i < it->second.older_count; ++i)
        pairs[count++] = it->second.older[i];
    }
  }
  bool in = false;
  for (u32 i = 0; i < count && !in; ++i) {
    const volatile uint64_t *w = words + size_t(pairs[i]) * 4;
    if (!w[1] || !w[3])
      continue;
    const uint64_t a = w[0], b = w[2];
    if (b < a)
      continue;
    uint64_t own = 0;  // port 550: the renderer's own draws inside it
    if (!PairOwnSamples(pairs[i], words, own))
      continue;
    float ratio = g_occlusion_ratio[pairs[i]].load(std::memory_order_acquire);
    if (!(ratio > 0.0f))
      ratio = 1.0f;
    samples = u32(std::min(double(OcclusionGameSamples(a, b, own)) / double(ratio) + 0.5, double(0xFFFFFFFFu)));
    g_occlusion_counts[samples ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
    in = true;
  }
  int answer = kOcclusionIn;
  if (!in) {
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch()).count());
    answer = !known ? kOcclusionNever : now_ns - begun_ns < 1'000'000'000ull ? kOcclusionPending : kOcclusionStale;
    g_occlusion_counts[answer == kOcclusionPending ? 2 : 3].fetch_add(1, std::memory_order_relaxed);
  }
  static std::atomic<uint32_t> calls{0};
  const uint32_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 4 || n % 2000 == 0)
    RGPU_INFO("[renut] occlusion queries (renut_occlusion_real, OcclusionLatest), so far: {} with the GPU's count ({} "
              "of them 0 samples), {} not in yet, {} never issued or stale; this one {:08X}: {}",
              g_occlusion_counts[0].load() + g_occlusion_counts[1].load(), g_occlusion_counts[1].load(),
              g_occlusion_counts[2].load(), g_occlusion_counts[3].load(), query,
              in ? fmt::format("{} samples", samples)
                 : std::string(answer == kOcclusionPending ? "not in yet"
                               : answer == kOcclusionNever ? "never issued" : "stale"));
  return answer;
}

// The samples GetData reads for an issued query: the GPU's count once both reports are in, else the fallback.
u32 OcclusionSamples(u32 query, u32 fallback) {
  if (!RealOcclusionOn())
    return fallback;
  const volatile uint64_t *words = g_occlusion_words.load(std::memory_order_acquire);
  u32 pair = 0;
  bool have = false;
  {
    std::lock_guard lock(g_occlusion_mutex);
    const auto it = g_occlusion_queries.find(query);
    if (it != g_occlusion_queries.end() && it->second.ended) {
      pair = it->second.pair;
      have = true;
    }
  }
  u32 samples = fallback;
  if (!have || !words) {
    g_occlusion_counts[3].fetch_add(1, std::memory_order_relaxed);
  } else {
    const volatile uint64_t *w = words + size_t(pair) * 4;
    uint64_t own = 0;  // port 550: the renderer's own draws inside it
    if (w[1] && w[3] && PairOwnSamples(pair, words, own)) {
      const uint64_t a = w[0], b = w[2];
      samples = b >= a ? u32(std::min<uint64_t>(OcclusionGameSamples(a, b, own), 0xFFFFFFFFull)) : fallback;
      g_occlusion_counts[samples ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
    } else {
      g_occlusion_counts[2].fetch_add(1, std::memory_order_relaxed);
    }
  }
  static std::atomic<uint32_t> calls{0};
  if ((calls.fetch_add(1, std::memory_order_relaxed) + 1) % 5000 == 0)
    RGPU_INFO("[renut] occlusion queries (renut_occlusion_real), so far: {} answered with the GPU's count ({} of them 0 "
              "samples: culled), {} not in yet (visible), {} without a pair (visible)",
              g_occlusion_counts[0].load() + g_occlusion_counts[1].load(), g_occlusion_counts[1].load(),
              g_occlusion_counts[2].load(), g_occlusion_counts[3].load());
  return samples;
}

bool AnswerOcclusionQuery(u32 query) {
  if (!banjo::renut_gpu::OcclusionQueriesOn())
    return false;
  u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(q[20] & 0x40))
    return false;
  const u32 blocks = std::min<u32>(QueryBe(q + 148), 30);
  // Port 395 (Gears-NX): the GPU's count in the first block and 0 in the rest with renut_occlusion_real; off, 1000 in
  // every block, as before.
  const bool real = RealOcclusionOn();
  u32 samples = real ? OcclusionSamples(query, kQueryFakeSamples) : kQueryFakeSamples;
  bool answered = false;
  for (u32 i = 0; i < blocks; ++i) {
    const u32 pointer = QueryBe(q + 28 + 4 * i);
    if (!pointer)
      continue;
    // Every issued query, not only blocks holding the sentinel (under Renut they hold zeros or leftover memory): the
    // reference's answer for every query is 1000 passed.
    u8 *block = GuestPhysicalPtr<u8>(QueryBlockPhysical(pointer));
    std::memset(block, 0, 64);
    QueryLe(block + 0, samples);   // Total_A
    QueryLe(block + 16, samples);  // ZPass_A
    if (real)
      samples = 0;  // port 395: the later blocks add nothing (the count is the first block's)
    answered = true;
  }
  if (answered) {
    std::memset(q + 24, 0, 4);
    static uint32_t logged = 0;
    if (logged++ < 4)
      RGPU_INFO("[renut] occlusion query {:08X}: {} block(s) answered with {} samples passed, as the reference's GPU "
                "does (blur_renut_occlusion_queries)", query, blocks, kQueryFakeSamples);
  }
  return answered;
}
}  // namespace renut::gpu::native

// blur-nx (2026-11-10/11, port 76; its key 213): D3DQuery_GetData(query, data, size, flags) at the game's own address:
// the answer above, then the game's GetData (its __imp__), whose result the game gets. Under the emulated renderer the
// game's GetData alone (BANJO_RENUT_HOOK). One line in the hook list: RENUT_D3DQUERY_GETDATA_HOOK(sub_8224CD70);
// (blur-nx's address; the base registers none, see AnswerOcclusionQuery).
#define RENUT_D3DQUERY_GETDATA_HOOK(subroutine)                                                                   \
  REX_IMPORT(__imp__##subroutine, renut_query_get_data_original_##subroutine, u32(u32, u32, u32, u32));          \
  static u32 renut_query_get_data_##subroutine(u32 query, u32 data, u32 size, u32 flags) {                        \
    ::renut::gpu::native::AnswerOcclusionQuery(query);                                                            \
    return renut_query_get_data_original_##subroutine(query, data, size, flags);                                  \
  }                                                                                                               \
  BANJO_RENUT_HOOK(subroutine, renut_query_get_data_##subroutine)

// Port 395 (Gears-NX; renut_occlusion_real): a port's D3DQuery_Issue (the device at query +0, flags bit 2 BEGIN, bit 1
// END), the game's own first, then the query's report into the render thread's stream. One line in the hook list:
// RENUT_D3DQUERY_ISSUE_HOOK(sub_82242AC0); (Gears' address; the base registers none).
#define RENUT_D3DQUERY_ISSUE_HOOK(subroutine)                                                                     \
  REX_IMPORT(__imp__##subroutine, renut_query_issue_original_##subroutine, void(u32, u32));                       \
  static void renut_query_issue_##subroutine(u32 query, u32 flags) {                                              \
    renut_query_issue_original_##subroutine(query, flags);                                                        \
    ::renut::gpu::native::NoteOcclusionIssue(query, flags);                                                       \
  }                                                                                                               \
  BANJO_RENUT_HOOK(subroutine, renut_query_issue_##subroutine)

// Port 629 (nier-nx dc28b744, 2026-12-08; LoLrD/nier-nx): the XDK's D3DDevice_GpuLoadShaderConstantF4Pointer(device,
// pixel, start, count, constant buffer, offset in vectors) loads a shader's float constants from a constant buffer by a
// LOAD_ALU_CONSTANT packet the game's own code writes into its ring, past every SetShaderConstantF: Renut never saw them
// (NieR's sky, many of its materials and every effect pass drew with the constants before). At the game's own address the
// constants are copied from the buffer (its data address at +24, as a vertex buffer's) into the device's m_Constants and
// their groups marked in m_Pending, as SetVertexShaderConstantF / SetPixelShaderConstantF do. Hardened: at most 256
// registers, the device, the buffer and its data checked. renut_gpu_load_shader_constants = false: the game's own
// function, as before. One line in the hook list: RENUT_GPU_LOAD_SHADER_CONSTANTS_HOOK(sub_8260C7D0); (NieR's address;
// the base registers none: Katamari does not call it).
REXCVAR_DEFINE_BOOL(renut_gpu_load_shader_constants, true, "Renut",
                    "A port's D3DDevice_GpuLoadShaderConstantF4Pointer (RENUT_GPU_LOAD_SHADER_CONSTANTS_HOOK) copies "
                    "the constants into the device as SetShaderConstantF does (nier-nx). false: the game's own "
                    "function, whose ring packet Renut does not read")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
namespace renut::gpu::native {
bool GpuLoadShaderConstantsOn() {
  static const bool on = REXCVAR_GET(renut_gpu_load_shader_constants);
  return on;
}
void GpuLoadShaderConstantF4Pointer(u32 device_va, u32 pixel, u32 start, u32 count, u32 buffer_va, u32 offset) {
  auto *device = GuestPtr<d3d::Device>(device_va);
  const auto *buffer = GuestPtr<const be_u32>(buffer_va);
  if (!device || !buffer || !count || start >= 256)
    return;
  count = std::min(count, 256u - start);
  const u32 data_va = u32(buffer[6]) + offset * 16;
  const auto *data = GuestPtr<const u8>(data_va);
  if (!data)
    return;
  auto *registers = pixel ? device->m_Constants.PixelShaderF : device->m_Constants.VertexShaderF;
  std::memcpy(registers[start], data, size_t(count) * 16);
  uint64_t mask = 0;
  for (u32 group = start >> 2; group <= (start + count - 1) >> 2; ++group)
    mask |= uint64_t(1) << (63 - group);
  device->m_Pending[pixel ? 1 : 0] = uint64_t(device->m_Pending[pixel ? 1 : 0]) | mask;
  static uint32_t logged = 0;
  if (logged++ < 4)
    RGPU_INFO("[renut] GpuLoadShaderConstantF4Pointer: {} constants {}-{} from {:08X} (renut_gpu_load_shader_constants)",
              pixel ? "pixel" : "vertex", start, start + count - 1, data_va);
}
}  // namespace renut::gpu::native
#define RENUT_GPU_LOAD_SHADER_CONSTANTS_HOOK(subroutine)                                                           \
  REX_IMPORT(__imp__##subroutine, renut_gpu_load_constants_original_##subroutine,                                 \
             void(u32, u32, u32, u32, u32, u32));                                                                \
  static void renut_gpu_load_constants_##subroutine(u32 device, u32 pixel, u32 start, u32 count, u32 buffer,        \
                                                    u32 offset) {                                                   \
    if (::renut::gpu::native::GpuLoadShaderConstantsOn()) {                                                         \
      ::renut::gpu::native::GpuLoadShaderConstantF4Pointer(device, pixel, start, count, buffer, offset);            \
      return;                                                                                                       \
    }                                                                                                               \
    renut_gpu_load_constants_original_##subroutine(device, pixel, start, count, buffer, offset);                    \
  }                                                                                                                 \
  BANJO_RENUT_HOOK(subroutine, renut_gpu_load_constants_##subroutine)

// Render states, by their index in N&B's table (off_82E506F0).
BANJO_RENUT_HOOK(sub_83026118, SetRenderStateHook<10>);  // D3DDevice_SetRenderState_ZEnable  // MPayne3-nx: N&B sub_82635740, render state 10 setter (state table record 10)
BANJO_RENUT_HOOK(sub_83026188, SetRenderStateHook<11>);  // D3DDevice_SetRenderState_ZFunc  // MPayne3-nx: N&B sub_821CB040, render state 11 setter (state table record 11)
BANJO_RENUT_HOOK(sub_83026158, SetRenderStateHook<12>);  // D3DDevice_SetRenderState_ZWriteEnable  // MPayne3-nx: N&B sub_82635780, render state 12 setter (state table record 12)
BANJO_RENUT_HOOK(sub_83025A20, SetRenderStateHook<13>);  // D3DDevice_SetRenderState_FillMode  // MPayne3-nx: N&B sub_8225D148, render state 13 setter (state table record 13)
BANJO_RENUT_HOOK(sub_830259F0, SetRenderStateHook<14>);  // D3DDevice_SetRenderState_CullMode  // MPayne3-nx: N&B sub_8225D168, render state 14 setter (state table record 14)
BANJO_RENUT_HOOK(sub_83025A88, SetRenderStateHook<15>);  // D3DDevice_SetRenderState_AlphaBlendEnable  // MPayne3-nx: N&B sub_821F9748, render state 15 setter (state table record 15)
BANJO_RENUT_HOOK(sub_83025E18, SetRenderStateHook<16>);  // D3DDevice_SetRenderState_SeparateAlphaBlendEnable  // MPayne3-nx: N&B sub_821F96C0, render state 16 setter (state table record 16)
BANJO_RENUT_HOOK(sub_83025F40, SetRenderStateHook<17>);  // D3DDevice_SetRenderState_BlendFactor  // MPayne3-nx: N&B sub_8223D118, render state 17 setter (state table record 17)
BANJO_RENUT_HOOK(sub_83025BA8, SetRenderStateHook<18>);  // D3DDevice_SetRenderState_SrcBlend  // MPayne3-nx: N&B sub_821FF1D0, render state 18 setter (state table record 18)
BANJO_RENUT_HOOK(sub_83025C38, SetRenderStateHook<19>);  // D3DDevice_SetRenderState_DestBlend  // MPayne3-nx: N&B sub_821FF8D8, render state 19 setter (state table record 19)
BANJO_RENUT_HOOK(sub_83025B18, SetRenderStateHook<20>);  // D3DDevice_SetRenderState_BlendOp  // MPayne3-nx: N&B sub_821F54F0, render state 20 setter (state table record 20)
BANJO_RENUT_HOOK(sub_83025D38, SetRenderStateHook<21>);  // D3DDevice_SetRenderState_SrcBlendAlpha  // MPayne3-nx: N&B sub_82235CD8, render state 21 setter (state table record 21)
BANJO_RENUT_HOOK(sub_83025DA8, SetRenderStateHook<22>);  // D3DDevice_SetRenderState_DestBlendAlpha  // MPayne3-nx: N&B sub_821EFB00, render state 22 setter (state table record 22)
BANJO_RENUT_HOOK(sub_83025CC8, SetRenderStateHook<23>);  // D3DDevice_SetRenderState_BlendOpAlpha  // MPayne3-nx: N&B sub_821EE830, render state 23 setter (state table record 23)
BANJO_RENUT_HOOK(sub_83025A50, SetRenderStateHook<24>);  // D3DDevice_SetRenderState_AlphaTestEnable  // MPayne3-nx: N&B sub_82635498, render state 24 setter (state table record 24)
BANJO_RENUT_HOOK(sub_83025EB0, SetRenderStateHook<25>);  // D3DDevice_SetRenderState_AlphaRef  // MPayne3-nx: N&B sub_82635550, render state 25 setter (state table record 25)
BANJO_RENUT_HOOK(sub_83025F10, SetRenderStateHook<26>);  // D3DDevice_SetRenderState_AlphaFunc  // MPayne3-nx: N&B sub_826355B8, render state 26 setter (state table record 26)
BANJO_RENUT_HOOK(sub_830261C0, SetRenderStateHook<27>);  // D3DDevice_SetRenderState_StencilEnable  // MPayne3-nx: N&B sub_826357C0, render state 27 setter (state table record 27)
BANJO_RENUT_HOOK(sub_83026200, SetRenderStateHook<28>);  // D3DDevice_SetRenderState_TwoSidedStencilMode  // MPayne3-nx: N&B sub_82635800, render state 28 setter (state table record 28)
BANJO_RENUT_HOOK(sub_83026268, SetRenderStateHook<29>);  // D3DDevice_SetRenderState_StencilFail  // MPayne3-nx: N&B sub_82635868, render state 29 setter (state table record 29)
BANJO_RENUT_HOOK(sub_830262A0, SetRenderStateHook<30>);  // D3DDevice_SetRenderState_StencilZFail  // MPayne3-nx: N&B sub_826358A0, render state 30 setter (state table record 30)
BANJO_RENUT_HOOK(sub_830262D8, SetRenderStateHook<31>);  // D3DDevice_SetRenderState_StencilPass  // MPayne3-nx: N&B sub_826358D8, render state 31 setter (state table record 31)
BANJO_RENUT_HOOK(sub_83026238, SetRenderStateHook<32>);  // D3DDevice_SetRenderState_StencilFunc  // MPayne3-nx: N&B sub_82635838, render state 32 setter (state table record 32)
BANJO_RENUT_HOOK(sub_830263D8, SetRenderStateHook<33>);  // D3DDevice_SetRenderState_StencilRef  // MPayne3-nx: N&B sub_826359D8, render state 33 setter (state table record 33)
BANJO_RENUT_HOOK(sub_830263F8, SetRenderStateHook<34>);  // D3DDevice_SetRenderState_StencilMask  // MPayne3-nx: N&B sub_826359F8, render state 34 setter (state table record 34)
BANJO_RENUT_HOOK(sub_83026418, SetRenderStateHook<35>);  // D3DDevice_SetRenderState_StencilWriteMask  // MPayne3-nx: N&B sub_82635A18, render state 35 setter (state table record 35)
BANJO_RENUT_HOOK(sub_83026338, SetRenderStateHook<36>);  // D3DDevice_SetRenderState_CCWStencilFail  // MPayne3-nx: N&B sub_82635938, render state 36 setter (state table record 36)
BANJO_RENUT_HOOK(sub_83026370, SetRenderStateHook<37>);  // D3DDevice_SetRenderState_CCWStencilZFail  // MPayne3-nx: N&B sub_82635970, render state 37 setter (state table record 37)
BANJO_RENUT_HOOK(sub_830263A8, SetRenderStateHook<38>);  // D3DDevice_SetRenderState_CCWStencilPass  // MPayne3-nx: N&B sub_826359A8, render state 38 setter (state table record 38)
BANJO_RENUT_HOOK(sub_83026308, SetRenderStateHook<39>);  // D3DDevice_SetRenderState_CCWStencilFunc  // MPayne3-nx: N&B sub_82635908, render state 39 setter (state table record 39)
BANJO_RENUT_HOOK(sub_83026438, SetRenderStateHook<40>);  // D3DDevice_SetRenderState_CCWStencilRef  // MPayne3-nx: N&B sub_82635A38, render state 40 setter (state table record 40)
BANJO_RENUT_HOOK(sub_83026458, SetRenderStateHook<41>);  // D3DDevice_SetRenderState_CCWStencilMask  // MPayne3-nx: N&B sub_82635A58, render state 41 setter (state table record 41)
BANJO_RENUT_HOOK(sub_83026478, SetRenderStateHook<42>);  // D3DDevice_SetRenderState_CCWStencilWriteMask  // MPayne3-nx: N&B sub_82635A78, render state 42 setter (state table record 42)
BANJO_RENUT_HOOK(sub_83026498, SetRenderStateHook<43>);  // D3DDevice_SetRenderState_ClipPlaneEnable  // MPayne3-nx: N&B sub_8225D188, render state 43 setter (state table record 43)
BANJO_RENUT_HOOK(sub_830267C8, SetRenderStateHook<44>);  // D3DDevice_SetRenderState_PointSize  // MPayne3-nx: N&B sub_82635CC0, render state 44 setter (state table record 44)
BANJO_RENUT_HOOK(sub_83026820, SetRenderStateHook<45>);  // D3DDevice_SetRenderState_PointSizeMin  // MPayne3-nx: N&B sub_82635D20, render state 45 setter (state table record 45)
BANJO_RENUT_HOOK(sub_830267B8, SetRenderStateHook<46>);  // D3DDevice_SetRenderState_PointSpriteEnable  // MPayne3-nx: N&B sub_82635CB0, render state 46 setter (state table record 46)
BANJO_RENUT_HOOK(sub_83026870, SetRenderStateHook<47>);  // D3DDevice_SetRenderState_PointSizeMax  // MPayne3-nx: N&B sub_822371C0, render state 47 setter (state table record 47)
BANJO_RENUT_HOOK(sub_83026668, SetRenderStateHook<48>);  // D3DDevice_SetRenderState_MultiSampleAntiAlias  // MPayne3-nx: N&B sub_82635B98, render state 48 setter (state table record 48)
BANJO_RENUT_HOOK(sub_83026698, SetRenderStateHook<49>);  // D3DDevice_SetRenderState_MultiSampleMask  // MPayne3-nx: N&B sub_82635BC8, render state 49 setter (state table record 49)
BANJO_RENUT_HOOK(sub_830285A0, SetRenderStateHook<50>);  // D3DDevice_SetRenderState_ScissorTestEnable  // MPayne3-nx: N&B sub_82635AA8, render state 50 setter (state table record 50)
BANJO_RENUT_HOOK(sub_830264F8, SetRenderStateHook<51>);  // D3DDevice_SetRenderState_SlopeScaleDepthBias  // MPayne3-nx: N&B sub_82635AC0, render state 51 setter (state table record 51)
BANJO_RENUT_HOOK(sub_830265C0, SetRenderStateHook<52>);  // D3DDevice_SetRenderState_DepthBias  // MPayne3-nx: N&B sub_821CAFA8, render state 52 setter (state table record 52)
BANJO_RENUT_HOOK(sub_830266B8, SetRenderStateHook<53>);  // D3DDevice_SetRenderState_ColorWriteEnable  // MPayne3-nx: N&B sub_821CAF70, render state 53 setter (state table record 53)
BANJO_RENUT_HOOK(sub_830266F8, SetRenderStateHook<54>);  // D3DDevice_SetRenderState_ColorWriteEnable1  // MPayne3-nx: N&B sub_82635BF0, render state 54 setter (state table record 54)
BANJO_RENUT_HOOK(sub_83026738, SetRenderStateHook<55>);  // D3DDevice_SetRenderState_ColorWriteEnable2  // MPayne3-nx: N&B sub_82635C30, render state 55 setter (state table record 55)
BANJO_RENUT_HOOK(sub_83026778, SetRenderStateHook<56>);  // D3DDevice_SetRenderState_ColorWriteEnable3  // MPayne3-nx: N&B sub_82635C70, render state 56 setter (state table record 56)
BANJO_RENUT_HOOK(sub_83026F40, SetRenderStateHook<57>);  // D3DDevice_SetRenderState_TessellationMode  // MPayne3-nx: N&B sub_826363C8, render state 57 setter (state table record 57)
BANJO_RENUT_HOOK(sub_83026ED0, SetRenderStateHook<58>);  // D3DDevice_SetRenderState_MinTessellationLevel  // MPayne3-nx: N&B sub_82636358, render state 58 setter (state table record 58)
BANJO_RENUT_HOOK(sub_83026F08, SetRenderStateHook<59>);  // D3DDevice_SetRenderState_MaxTessellationLevel  // MPayne3-nx: N&B sub_82636390, render state 59 setter (state table record 59)
BANJO_RENUT_HOOK(sub_830268C0, SetRenderStateHook<60>);  // D3DDevice_SetRenderState_Wrap0  // MPayne3-nx: N&B sub_82635D88, render state 60 setter (state table record 60)
BANJO_RENUT_HOOK(sub_830268E0, SetRenderStateHook<61>);  // D3DDevice_SetRenderState_Wrap1  // MPayne3-nx: N&B sub_82635DA8, render state 61 setter (state table record 61)
BANJO_RENUT_HOOK(sub_83026908, SetRenderStateHook<62>);  // D3DDevice_SetRenderState_Wrap2  // MPayne3-nx: N&B sub_82635DD0, render state 62 setter (state table record 62)
BANJO_RENUT_HOOK(sub_83026930, SetRenderStateHook<63>);  // D3DDevice_SetRenderState_Wrap3  // MPayne3-nx: N&B sub_82635DF8, render state 63 setter (state table record 63)
BANJO_RENUT_HOOK(sub_83026958, SetRenderStateHook<64>);  // D3DDevice_SetRenderState_Wrap4  // MPayne3-nx: N&B sub_82635E20, render state 64 setter (state table record 64)
BANJO_RENUT_HOOK(sub_83026980, SetRenderStateHook<65>);  // D3DDevice_SetRenderState_Wrap5  // MPayne3-nx: N&B sub_82635E48, render state 65 setter (state table record 65)
BANJO_RENUT_HOOK(sub_830269A8, SetRenderStateHook<66>);  // D3DDevice_SetRenderState_Wrap6  // MPayne3-nx: N&B sub_82635E70, render state 66 setter (state table record 66)
BANJO_RENUT_HOOK(sub_830269D0, SetRenderStateHook<67>);  // D3DDevice_SetRenderState_Wrap7  // MPayne3-nx: N&B sub_82635E98, render state 67 setter (state table record 67)
BANJO_RENUT_HOOK(sub_830269F0, SetRenderStateHook<68>);  // D3DDevice_SetRenderState_Wrap8  // MPayne3-nx: N&B sub_82635EB8, render state 68 setter (state table record 68)
BANJO_RENUT_HOOK(sub_83026A10, SetRenderStateHook<69>);  // D3DDevice_SetRenderState_Wrap9  // MPayne3-nx: N&B sub_82635ED8, render state 69 setter (state table record 69)
BANJO_RENUT_HOOK(sub_83026A38, SetRenderStateHook<70>);  // D3DDevice_SetRenderState_Wrap10  // MPayne3-nx: N&B sub_82635F00, render state 70 setter (state table record 70)
BANJO_RENUT_HOOK(sub_83026A60, SetRenderStateHook<71>);  // D3DDevice_SetRenderState_Wrap11  // MPayne3-nx: N&B sub_82635F28, render state 71 setter (state table record 71)
BANJO_RENUT_HOOK(sub_83026A88, SetRenderStateHook<72>);  // D3DDevice_SetRenderState_Wrap12  // MPayne3-nx: N&B sub_82635F50, render state 72 setter (state table record 72)
BANJO_RENUT_HOOK(sub_83026AB0, SetRenderStateHook<73>);  // D3DDevice_SetRenderState_Wrap13  // MPayne3-nx: N&B sub_82635F78, render state 73 setter (state table record 73)
BANJO_RENUT_HOOK(sub_83026AD8, SetRenderStateHook<74>);  // D3DDevice_SetRenderState_Wrap14  // MPayne3-nx: N&B sub_82635FA0, render state 74 setter (state table record 74)
BANJO_RENUT_HOOK(sub_83026B00, SetRenderStateHook<75>);  // D3DDevice_SetRenderState_Wrap15  // MPayne3-nx: N&B sub_82635FC8, render state 75 setter (state table record 75)
BANJO_RENUT_HOOK(sub_83026C20, SetRenderStateHook<76>);  // D3DDevice_SetRenderState_ViewportEnable  // MPayne3-nx: N&B sub_821D53E8, render state 76 setter (state table record 76)
BANJO_RENUT_HOOK(sub_83026C70, SetRenderStateHook<77>);  // D3DDevice_SetRenderState_HighPrecisionBlendEnable  // MPayne3-nx: N&B sub_826360F8, render state 77 setter (state table record 77)
BANJO_RENUT_HOOK(sub_83026D08, SetRenderStateHook<78>);  // D3DDevice_SetRenderState_HighPrecisionBlendEnable1  // MPayne3-nx: N&B sub_82636190, render state 78 setter (state table record 78)
BANJO_RENUT_HOOK(sub_83026DA0, SetRenderStateHook<79>);  // D3DDevice_SetRenderState_HighPrecisionBlendEnable2  // MPayne3-nx: N&B sub_82636228, render state 79 setter (state table record 79)
BANJO_RENUT_HOOK(sub_83026E38, SetRenderStateHook<80>);  // D3DDevice_SetRenderState_HighPrecisionBlendEnable3  // MPayne3-nx: N&B sub_826362C0, render state 80 setter (state table record 80)
BANJO_RENUT_HOOK(sub_83026F78, SetRenderStateHook<81>);  // D3DDevice_SetRenderState_HalfPixelOffset  // MPayne3-nx: N&B sub_82636400, render state 81 setter (state table record 81)
BANJO_RENUT_HOOK(sub_83026FB0, SetRenderStateHook<82>);  // D3DDevice_SetRenderState_PrimitiveResetEnable  // MPayne3-nx: N&B sub_82636438, render state 82 setter (state table record 82)
BANJO_RENUT_HOOK(sub_83026FE0, SetRenderStateHook<83>);  // D3DDevice_SetRenderState_PrimitiveResetIndex  // MPayne3-nx: N&B sub_82636468, render state 83 setter (state table record 83)
BANJO_RENUT_HOOK(sub_83027008, SetRenderStateHook<84>);  // D3DDevice_SetRenderState_AlphaToMaskEnable  // MPayne3-nx: N&B sub_82636490, render state 84 setter (state table record 84)
BANJO_RENUT_HOOK(sub_83027038, SetRenderStateHook<85>);  // D3DDevice_SetRenderState_AlphaToMaskOffsets  // MPayne3-nx: N&B sub_826364C0, render state 85 setter (state table record 85)
BANJO_RENUT_HOOK(sub_83027060, SetRenderStateHook<86>);  // D3DDevice_SetRenderState_GuardBand_X  // MPayne3-nx: N&B sub_826364E8, render state 86 setter (state table record 86)
BANJO_RENUT_HOOK(sub_83027090, SetRenderStateHook<87>);  // D3DDevice_SetRenderState_GuardBand_Y  // MPayne3-nx: N&B sub_82636518, render state 87 setter (state table record 87)
BANJO_RENUT_HOOK(sub_830270C0, SetRenderStateHook<88>);  // D3DDevice_SetRenderState_DiscardBand_X  // MPayne3-nx: N&B sub_82636548, render state 88 setter (state table record 88)
BANJO_RENUT_HOOK(sub_830270E8, SetRenderStateHook<89>);  // D3DDevice_SetRenderState_DiscardBand_Y  // MPayne3-nx: N&B sub_82636570, render state 89 setter (state table record 89)
BANJO_RENUT_HOOK(sub_830271B0, SetRenderStateHook<90>);  // D3DDevice_SetRenderState_HiStencilEnable  // MPayne3-nx: N&B sub_826365E0, render state 90 setter (state table record 90)
BANJO_RENUT_HOOK(sub_830271E0, SetRenderStateHook<91>);  // D3DDevice_SetRenderState_HiStencilWriteEnable  // MPayne3-nx: N&B sub_82636610, render state 91 setter (state table record 91)
BANJO_RENUT_HOOK(sub_83027210, SetRenderStateHook<92>);  // D3DDevice_SetRenderState_HiStencilFunc  // MPayne3-nx: N&B sub_82636640, render state 92 setter (state table record 92)
BANJO_RENUT_HOOK(sub_83027240, SetRenderStateHook<93>);  // D3DDevice_SetRenderState_HiStencilRef  // MPayne3-nx: N&B sub_82636670, render state 93 setter (state table record 93)
BANJO_RENUT_HOOK(sub_83027260, SetRenderStateHook<94>);  // D3DDevice_SetRenderState_PresentInterval  // MPayne3-nx: N&B sub_82636690, render state 94 setter (state table record 94)
BANJO_RENUT_HOOK(sub_83027270, SetRenderStateHook<95>);  // D3DDevice_SetRenderState_PresentImmediateThreshold  // MPayne3-nx: N&B sub_826366A0, render state 95 setter (state table record 95)
BANJO_RENUT_HOOK(sub_83027118, SetRenderStateHook<96>);  // D3DDevice_SetRenderState_HiZEnable  // MPayne3-nx: N&B sub_826365A0, render state 96 setter (state table record 96)
BANJO_RENUT_HOOK(sub_83027148, SetRenderStateHook<97>);  // D3DDevice_SetRenderState_HiZWriteEnable  // MPayne3-nx: N&B sub_82257938, render state 97 setter (state table record 97)
BANJO_RENUT_HOOK(sub_83026040, SetRenderStateHook<98>);  // D3DDevice_SetRenderState_LastPixel  // MPayne3-nx: N&B sub_82635660, render state 98 setter (state table record 98)
BANJO_RENUT_HOOK(sub_83026078, SetRenderStateHook<99>);  // D3DDevice_SetRenderState_LineWidth  // MPayne3-nx: N&B sub_82635698, render state 99 setter (state table record 99)
BANJO_RENUT_HOOK(sub_830260E8, SetRenderStateHook<100>);  // D3DDevice_SetRenderState_Buffer2Frames  // MPayne3-nx: N&B sub_82635710, render state 100 setter (state table record 100)

// Sampler states, by their index in N&B's table (off_82E50BD0).
BANJO_RENUT_HOOK(sub_83027A08, SetSamplerStateHook<0>);  // D3DDevice_SetSamplerState_AddressU  // MPayne3-nx: N&B sub_8224B2C0, sampler state 0 setter (state table record 0)
BANJO_RENUT_HOOK(sub_83027A58, SetSamplerStateHook<1>);  // D3DDevice_SetSamplerState_AddressV  // MPayne3-nx: N&B sub_821DB8C8, sampler state 1 setter (state table record 1)
BANJO_RENUT_HOOK(sub_83027AA8, SetSamplerStateHook<2>);  // D3DDevice_SetSamplerState_AddressW  // MPayne3-nx: N&B sub_82636C30, sampler state 2 setter (state table record 2)
BANJO_RENUT_HOOK(sub_83027998, SetSamplerStateHook<3>);  // D3DDevice_SetSamplerState_BorderColor  // MPayne3-nx: N&B sub_82636B90, sampler state 3 setter (state table record 3)
BANJO_RENUT_HOOK(sub_83027438, SetSamplerStateHook<4>);  // D3DDevice_SetSamplerState_MagFilter  // MPayne3-nx: N&B sub_821FE308, sampler state 4 setter (state table record 4)
BANJO_RENUT_HOOK(sub_83027290, SetSamplerStateHook<5>);  // D3DDevice_SetSamplerState_MinFilter  // MPayne3-nx: N&B sub_821FE3D0, sampler state 5 setter (state table record 5)
BANJO_RENUT_HOOK(sub_830275D8, SetSamplerStateHook<6>);  // D3DDevice_SetSamplerState_MipFilter  // MPayne3-nx: N&B sub_8225D108, sampler state 6 setter (state table record 6)
BANJO_RENUT_HOOK(sub_830277F8, SetSamplerStateHook<7>);  // D3DDevice_SetSamplerState_MipMapLodBias  // MPayne3-nx: N&B sub_82636A58, sampler state 7 setter (state table record 7)
BANJO_RENUT_HOOK(sub_83027898, SetSamplerStateHook<8>);  // D3DDevice_SetSamplerState_MaxMipLevel  // MPayne3-nx: N&B sub_821FE6D8, sampler state 8 setter (state table record 8)
BANJO_RENUT_HOOK(sub_830276D8, SetSamplerStateHook<9>);  // D3DDevice_SetSamplerState_MaxAnisotropy  // MPayne3-nx: N&B sub_82636938, sampler state 9 setter (state table record 9)
BANJO_RENUT_HOOK(sub_83027538, SetSamplerStateHook<10>);  // D3DDevice_SetSamplerState_MagFilterZ  // MPayne3-nx: N&B sub_826367D8, sampler state 10 setter (state table record 10)
BANJO_RENUT_HOOK(sub_83027390, SetSamplerStateHook<11>);  // D3DDevice_SetSamplerState_MinFilterZ  // MPayne3-nx: N&B sub_826366F8, sampler state 11 setter (state table record 11)
BANJO_RENUT_HOOK(sub_83027630, SetSamplerStateHook<12>);  // D3DDevice_SetSamplerState_SeparateZFilterEnable  // MPayne3-nx: N&B sub_82636890, sampler state 12 setter (state table record 12)
BANJO_RENUT_HOOK(sub_83027918, SetSamplerStateHook<13>);  // D3DDevice_SetSamplerState_MinMipLevel  // MPayne3-nx: N&B sub_82636B10, sampler state 13 setter (state table record 13)
BANJO_RENUT_HOOK(sub_83027AF8, SetSamplerStateHook<14>);  // D3DDevice_SetSamplerState_TrilinearThreshold  // MPayne3-nx: N&B sub_82636C80, sampler state 14 setter (state table record 14)
BANJO_RENUT_HOOK(sub_83027750, SetSamplerStateHook<15>);  // D3DDevice_SetSamplerState_AnisotropyBias  // MPayne3-nx: N&B sub_826369B0, sampler state 15 setter (state table record 15)
BANJO_RENUT_HOOK(sub_83027B50, SetSamplerStateHook<16>);  // D3DDevice_SetSamplerState_HGradientExpBias  // MPayne3-nx: N&B sub_82636CD8, sampler state 16 setter (state table record 16)
BANJO_RENUT_HOOK(sub_83027BA8, SetSamplerStateHook<17>);  // D3DDevice_SetSamplerState_VGradientExpBias  // MPayne3-nx: N&B sub_82636D30, sampler state 17 setter (state table record 17)
BANJO_RENUT_HOOK(sub_83027C00, SetSamplerStateHook<18>);  // D3DDevice_SetSamplerState_WhiteBorderColorW  // MPayne3-nx: N&B sub_82636D88, sampler state 18 setter (state table record 18)
BANJO_RENUT_HOOK(sub_83027C58, SetSamplerStateHook<19>);  // D3DDevice_SetSamplerState_PointBorderEnable  // MPayne3-nx: N&B sub_82636DE0, sampler state 19 setter (state table record 19)

BANJO_RENUT_UNHOOKED_HOOK(sub_821FE558, D3DDevice_SetTexture_hook);  // D3DDevice_SetTexture  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82BF2578, D3DDevice_SetTexture_hook);  // D3DDevice_SetTexture_Inline  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_HOOK(sub_83027E28, D3DDevice_SetStreamSource_hook);  // D3DDevice_SetStreamSource  // MPayne3-nx: N&B sub_821F9438, D3DDevice_SetStreamSource: stream sources +12836 + 4 * stream, the vertex fetch constants at +1776; reads r3-r7 (r8: an LTCG extra, the dirty bit, which the handler does not need)
BANJO_RENUT_HOOK(sub_83027F48, D3DDevice_SetIndices_hook);  // D3DDevice_SetIndices  // MPayne3-nx: N&B sub_821DE438, D3DDevice_SetIndices: swaps the index buffer at +12812; reads r3 r4
BANJO_RENUT_HOOK(sub_83031AB0, D3DDevice_SetVertexDeclaration_hook);  // D3DDevice_SetVertexDeclaration  // MPayne3-nx: N&B sub_821D5060, D3DDevice_SetVertexDeclaration: 5 instructions as Katamari's, the declaration at +12240; reads r3 r4
BANJO_RENUT_UNHOOKED_HOOK(sub_821F2090, D3DDevice_SetViewport_hook);  // D3DDevice_SetViewport  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_821F2110, D3D_SetViewport_hook);  // D3D_SetViewport  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_HOOK(sub_83027CB8, D3DDevice_SetScissorRect_hook);  // D3DDevice_SetScissorRect  // MPayne3-nx: N&B sub_821F2368, D3DDevice_SetScissorRect: the ScissorTestEnable setter calls it with device + 13052 (the rect, Katamari 12668 + 384); reads r3 r4
BANJO_RENUT_UNHOOKED_HOOK(sub_821F2460, D3D_SetSurfaceClip_hook);  // D3D_SetSurfaceClip  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_HOOK(sub_830286E0, D3DDevice_SetRenderTarget_hook);  // D3DDevice_SetRenderTarget  // MPayne3-nx: N&B sub_82248BD0, D3DDevice_SetRenderTarget: InitializePresentationParameters 0x830401F0 calls it after the surfaces, as N&B's; reads r3 r4 r5 (device, index, surface)
BANJO_RENUT_HOOK(sub_83028A70, D3DDevice_SetDepthStencilSurface_hook);  // D3DDevice_SetDepthStencilSurface  // MPayne3-nx: N&B sub_82248FB0, D3DDevice_SetDepthStencilSurface: stores +12832 (the depth target the ZEnable / StencilEnable setters read); reads r3 r4
BANJO_RENUT_UNHOOKED_HOOK(sub_82248F20, D3D_SetSurfaceInfo_hook);  // D3D_SetSurfaceInfo  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_821F9A48, D3DDevice_SetPredication_hook);  // D3DDevice_SetPredication  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK_SHARED(sub_826411C0, D3DDevice_SetCommandBufferPredication_hook);  // D3DDevice_SetCommandBufferPredication  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_821EFD38, D3DDevice_SetShaderGPRAllocation_hook);  // D3DDevice_SetShaderGPRAllocation  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82637208, D3D_CleanupGprAllocationSetup_hook);  // D3D_CleanupGprAllocationSetup  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_826414C0, D3DDevice_SetScreenExtentQueryMode_hook);  // D3DDevice_SetScreenExtentQueryMode  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82634C10, D3DDevice_UnsetAll_hook);  // D3DDevice_UnsetAll  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82255C98, D3D_ResetAllState_hook);  // D3D_ResetAllState  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK_SHARED(sub_82634B90, D3D_InvalidateConstants_hook);  // D3D_InvalidateConstants  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82640010, D3DDevice_BlockUntilIdle_hook);  // D3DDevice_BlockUntilIdle  // MPayne3-nx: not hooked (not placed yet)
// Through a thunk (j_D3DDevice_SetRenderTarget 0x82636EC8).
BANJO_RENUT_UNHOOKED_HOOK(sub_82636EC8, D3DDevice_SetRenderTarget_hook);  // D3DDevice_SetRenderTarget_Thunk  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82636ED0, D3DDevice_GetRenderTarget_hook);  // D3DDevice_GetRenderTarget  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82636F10, D3DDevice_GetDepthStencilSurface_hook);  // D3DDevice_GetDepthStencilSurface  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82636E40, D3DDevice_GetStreamSource_hook);  // D3DDevice_GetStreamSource  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_HOOK(sub_83027DD8, D3DDevice_GetViewport_hook);  // D3DDevice_GetViewport  // MPayne3-nx: N&B sub_82244B18, D3DDevice_GetViewport: copies the six viewport words +13024..+13044; reads r3 r4
BANJO_RENUT_UNHOOKED_HOOK(sub_826370E8, D3DDevice_SetClipPlane_hook);  // D3DDevice_SetClipPlane  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82637138, D3DDevice_SetVertexFetchConstant_hook);  // D3DDevice_SetVertexFetchConstant  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_821F0B40, D3DDevice_SetVertexShaderConstantB_hook);  // D3DDevice_SetVertexShaderConstantB  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82237208, D3DDevice_SetPixelShaderConstantB_hook);  // D3DDevice_SetPixelShaderConstantB  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_826374B0, D3DDevice_SetVertexShaderConstantI_hook);  // D3DDevice_SetVertexShaderConstantI  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_82637500, D3DDevice_SetPixelShaderConstantI_hook);  // D3DDevice_SetPixelShaderConstantI  // MPayne3-nx: not hooked (not placed yet)
BANJO_RENUT_UNHOOKED_HOOK(sub_8263ED90, D3DDevice_EndIndexedVertices_hook);  // D3DDevice_EndIndexedVertices  // MPayne3-nx: not hooked (not placed yet)

// Render state getters, by their index in N&B's table (off_82E506F0, field 0).
BANJO_RENUT_HOOK(sub_83026150, GetRenderStateHook<10>);  // D3DDevice_GetRenderState_ZEnable  // MPayne3-nx: N&B sub_82635778, render state 10 getter (state table record 10)
BANJO_RENUT_HOOK(sub_830261B0, GetRenderStateHook<11>);  // D3DDevice_GetRenderState_ZFunc  // MPayne3-nx: N&B sub_826357B0, render state 11 getter (state table record 11)
BANJO_RENUT_HOOK(sub_83026178, GetRenderStateHook<12>);  // D3DDevice_GetRenderState_ZWriteEnable  // MPayne3-nx: N&B sub_826357A0, render state 12 getter (state table record 12)
BANJO_RENUT_HOOK(sub_83025A40, GetRenderStateHook<13>);  // D3DDevice_GetRenderState_FillMode  // MPayne3-nx: N&B sub_82635488, render state 13 getter (state table record 13)
BANJO_RENUT_HOOK(sub_83025A10, GetRenderStateHook<14>);  // D3DDevice_GetRenderState_CullMode  // MPayne3-nx: N&B sub_82635478, render state 14 getter (state table record 14)
BANJO_RENUT_HOOK(sub_83025B08, GetRenderStateHook<15>);  // D3DDevice_GetRenderState_AlphaBlendEnable  // MPayne3-nx: N&B sub_826354D0, render state 15 getter (state table record 15)
BANJO_RENUT_HOOK(sub_83025EA0, GetRenderStateHook<16>);  // D3DDevice_GetRenderState_SeparateAlphaBlendEnable  // MPayne3-nx: N&B sub_82635540, render state 16 getter (state table record 16)
BANJO_RENUT_HOOK(sub_83025FD0, GetRenderStateHook<17>);  // D3DDevice_GetRenderState_BlendFactor  // MPayne3-nx: N&B sub_826355E8, render state 17 getter (state table record 17)
BANJO_RENUT_HOOK(sub_83025C28, GetRenderStateHook<18>);  // D3DDevice_GetRenderState_SrcBlend  // MPayne3-nx: N&B sub_826354F0, render state 18 getter (state table record 18)
BANJO_RENUT_HOOK(sub_83025CB8, GetRenderStateHook<19>);  // D3DDevice_GetRenderState_DestBlend  // MPayne3-nx: N&B sub_82635500, render state 19 getter (state table record 19)
BANJO_RENUT_HOOK(sub_83025B98, GetRenderStateHook<20>);  // D3DDevice_GetRenderState_BlendOp  // MPayne3-nx: N&B sub_826354E0, render state 20 getter (state table record 20)
BANJO_RENUT_HOOK(sub_83025D98, GetRenderStateHook<21>);  // D3DDevice_GetRenderState_SrcBlendAlpha  // MPayne3-nx: N&B sub_82635520, render state 21 getter (state table record 21)
BANJO_RENUT_HOOK(sub_83025E08, GetRenderStateHook<22>);  // D3DDevice_GetRenderState_DestBlendAlpha  // MPayne3-nx: N&B sub_82635530, render state 22 getter (state table record 22)
BANJO_RENUT_HOOK(sub_83025D28, GetRenderStateHook<23>);  // D3DDevice_GetRenderState_BlendOpAlpha  // MPayne3-nx: N&B sub_82635510, render state 23 getter (state table record 23)
BANJO_RENUT_HOOK(sub_83025A78, GetRenderStateHook<24>);  // D3DDevice_GetRenderState_AlphaTestEnable  // MPayne3-nx: N&B sub_826354C0, render state 24 getter (state table record 24)
BANJO_RENUT_HOOK(sub_83025EE8, GetRenderStateHook<25>);  // D3DDevice_GetRenderState_AlphaRef  // MPayne3-nx: N&B sub_82635588, render state 25 getter (state table record 25)
BANJO_RENUT_HOOK(sub_83025F30, GetRenderStateHook<26>);  // D3DDevice_GetRenderState_AlphaFunc  // MPayne3-nx: N&B sub_826355D8, render state 26 getter (state table record 26)
BANJO_RENUT_HOOK(sub_830261F8, GetRenderStateHook<27>);  // D3DDevice_GetRenderState_StencilEnable  // MPayne3-nx: N&B sub_826357F8, render state 27 getter (state table record 27)
BANJO_RENUT_HOOK(sub_83026228, GetRenderStateHook<28>);  // D3DDevice_GetRenderState_TwoSidedStencilMode  // MPayne3-nx: N&B sub_82635828, render state 28 getter (state table record 28)
BANJO_RENUT_HOOK(sub_83026290, GetRenderStateHook<29>);  // D3DDevice_GetRenderState_StencilFail  // MPayne3-nx: N&B sub_82635890, render state 29 getter (state table record 29)
BANJO_RENUT_HOOK(sub_830262C8, GetRenderStateHook<30>);  // D3DDevice_GetRenderState_StencilZFail  // MPayne3-nx: N&B sub_826358C8, render state 30 getter (state table record 30)
BANJO_RENUT_HOOK(sub_830262F8, GetRenderStateHook<31>);  // D3DDevice_GetRenderState_StencilPass  // MPayne3-nx: N&B sub_826358F8, render state 31 getter (state table record 31)
BANJO_RENUT_HOOK(sub_83026258, GetRenderStateHook<32>);  // D3DDevice_GetRenderState_StencilFunc  // MPayne3-nx: N&B sub_82635858, render state 32 getter (state table record 32)
BANJO_RENUT_HOOK(sub_830263F0, GetRenderStateHook<33>);  // D3DDevice_GetRenderState_StencilRef  // MPayne3-nx: N&B sub_826359F0, render state 33 getter (state table record 33)
BANJO_RENUT_HOOK(sub_83026410, GetRenderStateHook<34>);  // D3DDevice_GetRenderState_StencilMask  // MPayne3-nx: N&B sub_82635A10, render state 34 getter (state table record 34)
BANJO_RENUT_HOOK(sub_83026430, GetRenderStateHook<35>);  // D3DDevice_GetRenderState_StencilWriteMask  // MPayne3-nx: N&B sub_82635A30, render state 35 getter (state table record 35)
BANJO_RENUT_HOOK(sub_83026360, GetRenderStateHook<36>);  // D3DDevice_GetRenderState_CCWStencilFail  // MPayne3-nx: N&B sub_82635960, render state 36 getter (state table record 36)
BANJO_RENUT_HOOK(sub_83026398, GetRenderStateHook<37>);  // D3DDevice_GetRenderState_CCWStencilZFail  // MPayne3-nx: N&B sub_82635998, render state 37 getter (state table record 37)
BANJO_RENUT_HOOK(sub_830263C8, GetRenderStateHook<38>);  // D3DDevice_GetRenderState_CCWStencilPass  // MPayne3-nx: N&B sub_826359C8, render state 38 getter (state table record 38)
BANJO_RENUT_HOOK(sub_83026328, GetRenderStateHook<39>);  // D3DDevice_GetRenderState_CCWStencilFunc  // MPayne3-nx: N&B sub_82635928, render state 39 getter (state table record 39)
BANJO_RENUT_HOOK(sub_83026450, GetRenderStateHook<40>);  // D3DDevice_GetRenderState_CCWStencilRef  // MPayne3-nx: N&B sub_82635A50, render state 40 getter (state table record 40)
BANJO_RENUT_HOOK(sub_83026470, GetRenderStateHook<41>);  // D3DDevice_GetRenderState_CCWStencilMask  // MPayne3-nx: N&B sub_82635A70, render state 41 getter (state table record 41)
BANJO_RENUT_HOOK(sub_83026490, GetRenderStateHook<42>);  // D3DDevice_GetRenderState_CCWStencilWriteMask  // MPayne3-nx: N&B sub_82635A90, render state 42 getter (state table record 42)
BANJO_RENUT_HOOK(sub_830264E0, GetRenderStateHook<43>);  // D3DDevice_GetRenderState_ClipPlaneEnable  // MPayne3-nx: N&B sub_82635A98, render state 43 getter (state table record 43)
BANJO_RENUT_HOOK(sub_83026810, GetRenderStateHook<44>);  // D3DDevice_GetRenderState_PointSize  // MPayne3-nx: N&B sub_82635D10, render state 44 getter (state table record 44)
BANJO_RENUT_HOOK(sub_83026860, GetRenderStateHook<45>);  // D3DDevice_GetRenderState_PointSizeMin  // MPayne3-nx: N&B sub_82635D68, render state 45 getter (state table record 45)
BANJO_RENUT_HOOK(sub_830267C0, GetRenderStateHook<46>);  // D3DDevice_GetRenderState_PointSpriteEnable  // MPayne3-nx: N&B sub_82635CB8, render state 46 getter (state table record 46)
BANJO_RENUT_HOOK(sub_830268B0, GetRenderStateHook<47>);  // D3DDevice_GetRenderState_PointSizeMax  // MPayne3-nx: N&B sub_82635D78, render state 47 getter (state table record 47)
BANJO_RENUT_HOOK(sub_83026688, GetRenderStateHook<48>);  // D3DDevice_GetRenderState_MultiSampleAntiAlias  // MPayne3-nx: N&B sub_82635BB8, render state 48 getter (state table record 48)
BANJO_RENUT_HOOK(sub_830266B0, GetRenderStateHook<49>);  // D3DDevice_GetRenderState_MultiSampleMask  // MPayne3-nx: N&B sub_82635BE0, render state 49 getter (state table record 49)
BANJO_RENUT_HOOK(sub_830264F0, GetRenderStateHook<50>);  // D3DDevice_GetRenderState_ScissorTestEnable  // MPayne3-nx: N&B sub_82635AB8, render state 50 getter (state table record 50)
BANJO_RENUT_HOOK(sub_830265A0, GetRenderStateHook<51>);  // D3DDevice_GetRenderState_SlopeScaleDepthBias  // MPayne3-nx: N&B sub_82635B68, render state 51 getter (state table record 51)
BANJO_RENUT_HOOK(sub_83026658, GetRenderStateHook<52>);  // D3DDevice_GetRenderState_DepthBias  // MPayne3-nx: N&B sub_82635B88, render state 52 getter (state table record 52)
BANJO_RENUT_HOOK(sub_830266F0, GetRenderStateHook<53>);  // D3DDevice_GetRenderState_ColorWriteEnable  // MPayne3-nx: N&B sub_82635BE8, render state 53 getter (state table record 53)
BANJO_RENUT_HOOK(sub_83026730, GetRenderStateHook<54>);  // D3DDevice_GetRenderState_ColorWriteEnable1  // MPayne3-nx: N&B sub_82635C28, render state 54 getter (state table record 54)
BANJO_RENUT_HOOK(sub_83026770, GetRenderStateHook<55>);  // D3DDevice_GetRenderState_ColorWriteEnable2  // MPayne3-nx: N&B sub_82635C68, render state 55 getter (state table record 55)
BANJO_RENUT_HOOK(sub_830267B0, GetRenderStateHook<56>);  // D3DDevice_GetRenderState_ColorWriteEnable3  // MPayne3-nx: N&B sub_82635CA8, render state 56 getter (state table record 56)
BANJO_RENUT_HOOK(sub_83026F68, GetRenderStateHook<57>);  // D3DDevice_GetRenderState_TessellationMode  // MPayne3-nx: N&B sub_826363F0, render state 57 getter (state table record 57)
BANJO_RENUT_HOOK(sub_83026EF8, GetRenderStateHook<58>);  // D3DDevice_GetRenderState_MinTessellationLevel  // MPayne3-nx: N&B sub_82636380, render state 58 getter (state table record 58)
BANJO_RENUT_HOOK(sub_83026F30, GetRenderStateHook<59>);  // D3DDevice_GetRenderState_MaxTessellationLevel  // MPayne3-nx: N&B sub_826363B8, render state 59 getter (state table record 59)
BANJO_RENUT_HOOK(sub_83026B20, GetRenderStateHook<60>);  // D3DDevice_GetRenderState_Wrap0  // MPayne3-nx: N&B sub_82635FE8, render state 60 getter (state table record 60)
BANJO_RENUT_HOOK(sub_83026B30, GetRenderStateHook<61>);  // D3DDevice_GetRenderState_Wrap1  // MPayne3-nx: N&B sub_82635FF8, render state 61 getter (state table record 61)
BANJO_RENUT_HOOK(sub_83026B40, GetRenderStateHook<62>);  // D3DDevice_GetRenderState_Wrap2  // MPayne3-nx: N&B sub_82636008, render state 62 getter (state table record 62)
BANJO_RENUT_HOOK(sub_83026B50, GetRenderStateHook<63>);  // D3DDevice_GetRenderState_Wrap3  // MPayne3-nx: N&B sub_82636018, render state 63 getter (state table record 63)
BANJO_RENUT_HOOK(sub_83026B60, GetRenderStateHook<64>);  // D3DDevice_GetRenderState_Wrap4  // MPayne3-nx: N&B sub_82636028, render state 64 getter (state table record 64)
BANJO_RENUT_HOOK(sub_83026B70, GetRenderStateHook<65>);  // D3DDevice_GetRenderState_Wrap5  // MPayne3-nx: N&B sub_82636038, render state 65 getter (state table record 65)
BANJO_RENUT_HOOK(sub_83026B80, GetRenderStateHook<66>);  // D3DDevice_GetRenderState_Wrap6  // MPayne3-nx: N&B sub_82636048, render state 66 getter (state table record 66)
BANJO_RENUT_HOOK(sub_83026B90, GetRenderStateHook<67>);  // D3DDevice_GetRenderState_Wrap7  // MPayne3-nx: N&B sub_82636058, render state 67 getter (state table record 67)
BANJO_RENUT_HOOK(sub_83026BA0, GetRenderStateHook<68>);  // D3DDevice_GetRenderState_Wrap8  // MPayne3-nx: N&B sub_82636068, render state 68 getter (state table record 68)
BANJO_RENUT_HOOK(sub_83026BB0, GetRenderStateHook<69>);  // D3DDevice_GetRenderState_Wrap9  // MPayne3-nx: N&B sub_82636078, render state 69 getter (state table record 69)
BANJO_RENUT_HOOK(sub_83026BC0, GetRenderStateHook<70>);  // D3DDevice_GetRenderState_Wrap10  // MPayne3-nx: N&B sub_82636088, render state 70 getter (state table record 70)
BANJO_RENUT_HOOK(sub_83026BD0, GetRenderStateHook<71>);  // D3DDevice_GetRenderState_Wrap11  // MPayne3-nx: N&B sub_82636098, render state 71 getter (state table record 71)
BANJO_RENUT_HOOK(sub_83026BE0, GetRenderStateHook<72>);  // D3DDevice_GetRenderState_Wrap12  // MPayne3-nx: N&B sub_826360A8, render state 72 getter (state table record 72)
BANJO_RENUT_HOOK(sub_83026BF0, GetRenderStateHook<73>);  // D3DDevice_GetRenderState_Wrap13  // MPayne3-nx: N&B sub_826360B8, render state 73 getter (state table record 73)
BANJO_RENUT_HOOK(sub_83026C00, GetRenderStateHook<74>);  // D3DDevice_GetRenderState_Wrap14  // MPayne3-nx: N&B sub_826360C8, render state 74 getter (state table record 74)
BANJO_RENUT_HOOK(sub_83026C10, GetRenderStateHook<75>);  // D3DDevice_GetRenderState_Wrap15  // MPayne3-nx: N&B sub_826360D8, render state 75 getter (state table record 75)
BANJO_RENUT_HOOK(sub_83026C60, GetRenderStateHook<76>);  // D3DDevice_GetRenderState_ViewportEnable  // MPayne3-nx: N&B sub_826360E8, render state 76 getter (state table record 76)
BANJO_RENUT_HOOK(sub_83026D00, GetRenderStateHook<77>);  // D3DDevice_GetRenderState_HighPrecisionBlendEnable  // MPayne3-nx: N&B sub_82636188, render state 77 getter (state table record 77)
BANJO_RENUT_HOOK(sub_83026D98, GetRenderStateHook<78>);  // D3DDevice_GetRenderState_HighPrecisionBlendEnable1  // MPayne3-nx: N&B sub_82636220, render state 78 getter (state table record 78)
BANJO_RENUT_HOOK(sub_83026E30, GetRenderStateHook<79>);  // D3DDevice_GetRenderState_HighPrecisionBlendEnable2  // MPayne3-nx: N&B sub_826362B8, render state 79 getter (state table record 79)
BANJO_RENUT_HOOK(sub_83026EC8, GetRenderStateHook<80>);  // D3DDevice_GetRenderState_HighPrecisionBlendEnable3  // MPayne3-nx: N&B sub_82636350, render state 80 getter (state table record 80)
BANJO_RENUT_HOOK(sub_83026FA0, GetRenderStateHook<81>);  // D3DDevice_GetRenderState_HalfPixelOffset  // MPayne3-nx: N&B sub_82636428, render state 81 getter (state table record 81)
BANJO_RENUT_HOOK(sub_83026FD0, GetRenderStateHook<82>);  // D3DDevice_GetRenderState_PrimitiveResetEnable  // MPayne3-nx: N&B sub_82636458, render state 82 getter (state table record 82)
BANJO_RENUT_HOOK(sub_83027000, GetRenderStateHook<83>);  // D3DDevice_GetRenderState_PrimitiveResetIndex  // MPayne3-nx: N&B sub_82636488, render state 83 getter (state table record 83)
BANJO_RENUT_HOOK(sub_83027028, GetRenderStateHook<84>);  // D3DDevice_GetRenderState_AlphaToMaskEnable  // MPayne3-nx: N&B sub_826364B0, render state 84 getter (state table record 84)
BANJO_RENUT_HOOK(sub_83027058, GetRenderStateHook<85>);  // D3DDevice_GetRenderState_AlphaToMaskOffsets  // MPayne3-nx: N&B sub_826364E0, render state 85 getter (state table record 85)
BANJO_RENUT_HOOK(sub_83027088, GetRenderStateHook<86>);  // D3DDevice_GetRenderState_GuardBand_X  // MPayne3-nx: N&B sub_82636510, render state 86 getter (state table record 86)
BANJO_RENUT_HOOK(sub_830270B8, GetRenderStateHook<87>);  // D3DDevice_GetRenderState_GuardBand_Y  // MPayne3-nx: N&B sub_82636540, render state 87 getter (state table record 87)
BANJO_RENUT_HOOK(sub_830270E0, GetRenderStateHook<88>);  // D3DDevice_GetRenderState_DiscardBand_X  // MPayne3-nx: N&B sub_82636568, render state 88 getter (state table record 88)
BANJO_RENUT_HOOK(sub_83027110, GetRenderStateHook<89>);  // D3DDevice_GetRenderState_DiscardBand_Y  // MPayne3-nx: N&B sub_82636598, render state 89 getter (state table record 89)
BANJO_RENUT_HOOK(sub_830271D0, GetRenderStateHook<90>);  // D3DDevice_GetRenderState_HiStencilEnable  // MPayne3-nx: N&B sub_82636600, render state 90 getter (state table record 90)
BANJO_RENUT_HOOK(sub_83027200, GetRenderStateHook<91>);  // D3DDevice_GetRenderState_HiStencilWriteEnable  // MPayne3-nx: N&B sub_82636630, render state 91 getter (state table record 91)
BANJO_RENUT_HOOK(sub_83027230, GetRenderStateHook<92>);  // D3DDevice_GetRenderState_HiStencilFunc  // MPayne3-nx: N&B sub_82636660, render state 92 getter (state table record 92)
BANJO_RENUT_HOOK(sub_83027258, GetRenderStateHook<93>);  // D3DDevice_GetRenderState_HiStencilRef  // MPayne3-nx: N&B sub_82636688, render state 93 getter (state table record 93)
BANJO_RENUT_HOOK(sub_83027268, GetRenderStateHook<94>);  // D3DDevice_GetRenderState_PresentInterval  // MPayne3-nx: N&B sub_82636698, render state 94 getter (state table record 94)
BANJO_RENUT_HOOK(sub_83027280, GetRenderStateHook<95>);  // D3DDevice_GetRenderState_PresentImmediateThreshold  // MPayne3-nx: N&B sub_826366B0, render state 95 getter (state table record 95)
BANJO_RENUT_HOOK(sub_83027138, GetRenderStateHook<96>);  // D3DDevice_GetRenderState_HiZEnable  // MPayne3-nx: N&B sub_826365C0, render state 96 getter (state table record 96)
BANJO_RENUT_HOOK(sub_830271A0, GetRenderStateHook<97>);  // D3DDevice_GetRenderState_HiZWriteEnable  // MPayne3-nx: N&B sub_826365D0, render state 97 getter (state table record 97)
BANJO_RENUT_HOOK(sub_83026068, GetRenderStateHook<98>);  // D3DDevice_GetRenderState_LastPixel  // MPayne3-nx: N&B sub_82635688, render state 98 getter (state table record 98)
BANJO_RENUT_HOOK(sub_830260B8, GetRenderStateHook<99>);  // D3DDevice_GetRenderState_LineWidth  // MPayne3-nx: N&B sub_826356D8, render state 99 getter (state table record 99)
BANJO_RENUT_HOOK(sub_83026108, GetRenderStateHook<100>);  // D3DDevice_GetRenderState_Buffer2Frames  // MPayne3-nx: N&B sub_82635730, render state 100 getter (state table record 100)

// Sampler state getters (off_82E50BD0, field 0).
BANJO_RENUT_HOOK(sub_83027A40, GetSamplerStateHook<0>);  // D3DDevice_GetSamplerState_AddressU  // MPayne3-nx: N&B sub_82636C00, sampler state 0 getter (state table record 0)
BANJO_RENUT_HOOK(sub_83027A90, GetSamplerStateHook<1>);  // D3DDevice_GetSamplerState_AddressV  // MPayne3-nx: N&B sub_82636C18, sampler state 1 getter (state table record 1)
BANJO_RENUT_HOOK(sub_83027AE0, GetSamplerStateHook<2>);  // D3DDevice_GetSamplerState_AddressW  // MPayne3-nx: N&B sub_82636C68, sampler state 2 getter (state table record 2)
BANJO_RENUT_HOOK(sub_830279E0, GetSamplerStateHook<3>);  // D3DDevice_GetSamplerState_BorderColor  // MPayne3-nx: N&B sub_82636BD8, sampler state 3 getter (state table record 3)
BANJO_RENUT_HOOK(sub_83027500, GetSamplerStateHook<4>);  // D3DDevice_GetSamplerState_MagFilter  // MPayne3-nx: N&B sub_826367A0, sampler state 4 getter (state table record 4)
BANJO_RENUT_HOOK(sub_83027358, GetSamplerStateHook<5>);  // D3DDevice_GetSamplerState_MinFilter  // MPayne3-nx: N&B sub_826366C0, sampler state 5 getter (state table record 5)
BANJO_RENUT_HOOK(sub_83027618, GetSamplerStateHook<6>);  // D3DDevice_GetSamplerState_MipFilter  // MPayne3-nx: N&B sub_82636878, sampler state 6 getter (state table record 6)
BANJO_RENUT_HOOK(sub_83027858, GetSamplerStateHook<7>);  // D3DDevice_GetSamplerState_MipMapLodBias  // MPayne3-nx: N&B sub_82636AB8, sampler state 7 getter (state table record 7)
BANJO_RENUT_HOOK(sub_83027908, GetSamplerStateHook<8>);  // D3DDevice_GetSamplerState_MaxMipLevel  // MPayne3-nx: N&B sub_82636B00, sampler state 8 getter (state table record 8)
BANJO_RENUT_HOOK(sub_83027740, GetSamplerStateHook<9>);  // D3DDevice_GetSamplerState_MaxAnisotropy  // MPayne3-nx: N&B sub_826369A0, sampler state 9 getter (state table record 9)
BANJO_RENUT_HOOK(sub_830275C8, GetSamplerStateHook<10>);  // D3DDevice_GetSamplerState_MagFilterZ  // MPayne3-nx: N&B sub_82636868, sampler state 10 getter (state table record 10)
BANJO_RENUT_HOOK(sub_83027428, GetSamplerStateHook<11>);  // D3DDevice_GetSamplerState_MinFilterZ  // MPayne3-nx: N&B sub_82636790, sampler state 11 getter (state table record 11)
BANJO_RENUT_HOOK(sub_830276C8, GetSamplerStateHook<12>);  // D3DDevice_GetSamplerState_SeparateZFilterEnable  // MPayne3-nx: N&B sub_82636928, sampler state 12 getter (state table record 12)
BANJO_RENUT_HOOK(sub_83027988, GetSamplerStateHook<13>);  // D3DDevice_GetSamplerState_MinMipLevel  // MPayne3-nx: N&B sub_82636B80, sampler state 13 getter (state table record 13)
BANJO_RENUT_HOOK(sub_83027B38, GetSamplerStateHook<14>);  // D3DDevice_GetSamplerState_TrilinearThreshold  // MPayne3-nx: N&B sub_82636CC0, sampler state 14 getter (state table record 14)
BANJO_RENUT_HOOK(sub_830277B0, GetSamplerStateHook<15>);  // D3DDevice_GetSamplerState_AnisotropyBias  // MPayne3-nx: N&B sub_82636A10, sampler state 15 getter (state table record 15)
BANJO_RENUT_HOOK(sub_83027B90, GetSamplerStateHook<16>);  // D3DDevice_GetSamplerState_HGradientExpBias  // MPayne3-nx: N&B sub_82636D18, sampler state 16 getter (state table record 16)
BANJO_RENUT_HOOK(sub_83027BE8, GetSamplerStateHook<17>);  // D3DDevice_GetSamplerState_VGradientExpBias  // MPayne3-nx: N&B sub_82636D70, sampler state 17 getter (state table record 17)
BANJO_RENUT_HOOK(sub_83027C40, GetSamplerStateHook<18>);  // D3DDevice_GetSamplerState_WhiteBorderColorW  // MPayne3-nx: N&B sub_82636DC8, sampler state 18 getter (state table record 18)
BANJO_RENUT_HOOK(sub_83027CA0, GetSamplerStateHook<19>);  // D3DDevice_GetSamplerState_PointBorderEnable  // MPayne3-nx: N&B sub_82636E28, sampler state 19 getter (state table record 19)

// MPayne3-nx (2026-12-03): Max Payne 3's engine loads most of its shader constants with GPU constant loads from
// memory: 0x83028D70 (device r3, stage r4: 0 vertex / 1 pixel, first register r5, data r6, vector count r7) writes a
// LOAD_ALU_CONSTANT packet (header 0xC0022F00 with the device's predication bits from +13092; the data's GPU address;
// (stage * 256 + first) * 4; count * 4) for the GPU to read the data when it runs. Its callers (0x823CF510, 0x823D11D0)
// clear the group's m_Pending bit first, so D3D's draw-state flush would not overwrite the loaded registers with the
// shadow's. Renut's ring sink drops that packet, so nothing reached the draws: the title screen's text drew black
// (pc_rdc1, event 63: the pixel shader's float constants all zero but four). Here the data goes into the device's
// constant shadow (m_Constants.VertexShaderF, PixelShaderF following it as the GPU's register file does) and the groups
// are marked pending, which is what Renut's draws read; no packet is written. The data is taken at the call, where
// the GPU would take it when it runs the packet: the game fills its constant memory before it loads it.
namespace {
// MPayne3-nx (2026-12-13, mpayne3_diag_constant_loads): the loads since the last kick, their data as the call saw it.
struct Mp3LoadCopy {
  u32 va, first, count, at;  // at: index of the first word in g_mp3_load_words
  bool zero;                 // every word 0 at the call
};
struct Mp3LoadStats {
  u64 loads = 0, changed = 0, zero_then_set = 0;
  u32 example_word = 0, example_old = 0, example_new = 0, example_va = 0;
};
std::mutex g_mp3_load_mutex;
std::vector<Mp3LoadCopy> g_mp3_loads;
std::vector<u32> g_mp3_load_words;
std::unordered_map<u32, Mp3LoadStats> g_mp3_load_stats;  // by stage * 512 + first register (first: 0-511)
u64 g_mp3_load_kicks = 0, g_mp3_load_dropped = 0;
std::chrono::steady_clock::time_point g_mp3_load_last_log{};
bool Mp3DiagLoadsOn() {
  static const bool on = REXCVAR_GET(mpayne3_diag_constant_loads);
  return on;
}
void Mp3DiagNoteLoad(u32 va, const be_u32 *src, u32 first, u32 count) {
  const u32 n = std::min<u32>(count, 64) * 4;
  std::lock_guard<std::mutex> lock(g_mp3_load_mutex);
  if (g_mp3_loads.size() >= 8192) {
    ++g_mp3_load_dropped;
    return;
  }
  Mp3LoadCopy c{va, first, n / 4, u32(g_mp3_load_words.size()), true};
  for (u32 i = 0; i < n; ++i) {
    const u32 w = u32(src[i]);
    c.zero = c.zero && w == 0;
    g_mp3_load_words.push_back(w);
  }
  g_mp3_loads.push_back(c);
}
}  // namespace
namespace renut::gpu {
// The title device's kick (device.cpp KickDevice): each load's memory against its copy, then the copies dropped.
void Mp3DiagLoadsAtKick() {
  if (!Mp3DiagLoadsOn())
    return;
  std::lock_guard<std::mutex> lock(g_mp3_load_mutex);
  ++g_mp3_load_kicks;
  for (const Mp3LoadCopy &c : g_mp3_loads) {
    const auto *now = GuestPtr<const be_u32>(c.va);
    Mp3LoadStats &st = g_mp3_load_stats[c.first];
    ++st.loads;
    if (!now)
      continue;
    for (u32 i = 0; i < c.count * 4; ++i) {
      const u32 w = u32(now[i]), old = g_mp3_load_words[c.at + i];
      if (w != old) {
        ++st.changed;
        if (c.zero)
          ++st.zero_then_set;
        st.example_word = i;
        st.example_old = old;
        st.example_new = w;
        st.example_va = c.va;
        break;
      }
    }
  }
  g_mp3_loads.clear();
  g_mp3_load_words.clear();
  const auto t = std::chrono::steady_clock::now();
  if (t - g_mp3_load_last_log < std::chrono::seconds(10))
    return;
  g_mp3_load_last_log = t;
  u64 loads = 0, changed = 0;
  std::vector<std::pair<u32, Mp3LoadStats>> by_changed;
  for (const auto &[key, st] : g_mp3_load_stats) {
    loads += st.loads;
    changed += st.changed;
    if (st.changed)
      by_changed.push_back({key, st});
  }
  std::sort(by_changed.begin(), by_changed.end(),
            [](const auto &a, const auto &b) { return a.second.changed > b.second.changed; });
  std::string top;
  for (size_t i = 0; i < by_changed.size() && i < 10; ++i) {
    const auto &[key, st] = by_changed[i];
    top += fmt::format(" | {} c{}: {} of {} changed ({} were zero), e.g. {:08X} word {}: {} -> {}",
                       key >= 256 ? "ps" : "vs", key & 255, st.changed, st.loads, st.zero_then_set, st.example_va,
                       st.example_word, std::bit_cast<float>(st.example_old), std::bit_cast<float>(st.example_new));
  }
  RGPU_INFO("[mp3 loads] in 10 s: {} loads over {} kicks, {} changed between the call and the kick, {} not kept{}",
            loads, g_mp3_load_kicks, changed, g_mp3_load_dropped, top);
  g_mp3_load_stats.clear();
  g_mp3_load_kicks = 0;
  g_mp3_load_dropped = 0;
}
}  // namespace renut::gpu
BANJO_RENUT_HOOK_RAW(sub_83028D70) {  // MPayne3-nx: N&B sub_83028D70, GpuLoadShaderConstantF4Pointer: (device r3, stage r4 0 vertex / 1 pixel, first r5, data r6, count r7), writes LOAD_ALU_CONSTANT 0xC0022F00 into the ring with the data's physical address; reads r3-r7
  native::Device d = native::DeviceAt(ctx.r3.u32);
  const auto *src = GuestPtr<const be_u32>(ctx.r6.u32);
  const u32 first = (ctx.r4.u32 & 1) * 256 + ctx.r5.u32;
  const u32 count = ctx.r7.u32;
  if (!d || !src || first >= 512)
    return;
  constexpr u32 kShaderF = u32(offsetof(d3d::Device, m_Constants)) + u32(offsetof(d3d::Constants, VertexShaderF));
  u64 bits[2] = {0, 0};
  for (u32 i = 0; i < count && first + i < 512; ++i) {
    const u32 reg = first + i;
    for (u32 c = 0; c < 4; ++c)
      d.SetW(kShaderF + reg * 16 + c * 4, u32(src[i * 4 + c]));
    bits[reg >> 8] |= u64(1) << (63 - ((reg & 255) >> 2));  // m_Pending: bit 63 - group of four registers
  }
  if (bits[0])
    d.Dirty(0, bits[0]);
  if (bits[1])
    d.Dirty(1, bits[1]);
  if (Mp3DiagLoadsOn())  // MPayne3-nx (2026-12-13)
    Mp3DiagNoteLoad(ctx.r6.u32, src, first, std::min<u32>(count, 512 - first));
  // The first loads in the log (the stage, registers, the first vector), to see what the game loads this way.
  static std::atomic<u32> logged{0};
  if (logged.load(std::memory_order_relaxed) < 24 && logged.fetch_add(1, std::memory_order_relaxed) < 24)
    RGPU_INFO("[mp3 consts] load: device {:08X} stage {} registers {}..{} from {:08X}: {} {} {} {}", ctx.r3.u32,
              ctx.r4.u32, ctx.r5.u32, ctx.r5.u32 + count - 1, ctx.r6.u32, std::bit_cast<float>(u32(src[0])),
              std::bit_cast<float>(u32(src[1])), std::bit_cast<float>(u32(src[2])), std::bit_cast<float>(u32(src[3])));
}

// MPayne3-nx (2026-12-03, a diagnostic): D3DDevice_SetVertexShaderConstantFN 0x83031448 / SetPixelShaderConstantFN
// 0x83031520 (device r3, first register r4, data r5, vector count r6, pending mask r7: the shadow at device + (first +
// 120 / 376) * 16, the mask ORed into m_Pending[0] / [1]), run as they are, their first calls logged: which constants
// the game sets through D3D's shadow (the title screen's text drew black with c35 and others zero).
namespace {
std::atomic<u32> g_mp3_constant_fn_logged{0};
std::atomic<u32> g_mp3_constant_fn_lights{0};
std::atomic<u32> g_mp3_constant_fn_calls{0};
void LogConstantFN(const char *stage, PPCContext &ctx) {
  static const bool on = REXCVAR_GET(mpayne3_diag_constants);
  if (!on)
    return;
  // The lighting globals the frontend's lit shader reads (gDirectionalLight c19 .. gLightAmbient1 c34) were zero at
  // its draws: every call that touches them is logged (up to 30), the others' first 40, and every 2000th call's count.
  const u32 calls = g_mp3_constant_fn_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (calls % 2000 == 0)
    RGPU_INFO("[mp3 consts] {} FN calls so far", calls);
  const bool lights = ctx.r4.u32 <= 34 && ctx.r4.u32 + ctx.r6.u32 > 19;
  if (lights) {
    if (g_mp3_constant_fn_lights.fetch_add(1, std::memory_order_relaxed) >= 30)
      return;
  } else if (g_mp3_constant_fn_logged.load(std::memory_order_relaxed) >= 40 ||
             g_mp3_constant_fn_logged.fetch_add(1, std::memory_order_relaxed) >= 40) {
    return;
  }
  const auto *src = GuestPtr<const be_u32>(ctx.r5.u32);
  RGPU_INFO("[mp3 consts] {} FN: device {:08X} registers {}..{} mask {:016X} first {} {} {} {}", stage, ctx.r3.u32,
            ctx.r4.u32, ctx.r4.u32 + ctx.r6.u32 - 1, ctx.r7.u64, src ? std::bit_cast<float>(u32(src[0])) : 0.0f,
            src ? std::bit_cast<float>(u32(src[1])) : 0.0f, src ? std::bit_cast<float>(u32(src[2])) : 0.0f,
            src ? std::bit_cast<float>(u32(src[3])) : 0.0f);
}
}  // namespace
// MPayne3-nx (mpayne3_native_constant_fn): the two functions' effect on memory, natively. Their code (both the same but
// for the offsets): r10 = ((first + K) << 4) + device (K 120 vertex, 376 pixel); count vectors copied, the k-th from
// the 16 bytes at data + 16k (lvlx / lvrx: any alignment) to (r10 & ~15) + 16k (stvx: aligned), in groups of four then
// one by one; then the 64-bit word at device + M (M 0 vertex, 8 pixel) ORed with r7 (ld / or / std). The bytes move as
// they are (the loop's byte swaps cancel out). Each written page's card cleared, as the generated stores' REX_CARD.
// false (done by the caller with the recompiled function) for overlapping ranges or ranges across 0xE0000000 (the
// host offset of the physical views on some platforms).
namespace {
// bit 0 latched, bit 1 native (mpayne3_native_constant_fn), bit 2 the diagnostic, bit 3 mpayne3_native_row_copy,
// bit 4 mpayne3_list_no_yield
std::atomic<u32> g_mp3_fn_mode{0};
[[gnu::cold, gnu::noinline]] u32 LatchMp3FnMode() {
  const u32 mode = 1u | (REXCVAR_GET(mpayne3_native_constant_fn) ? 2u : 0u) |
                   (REXCVAR_GET(mpayne3_diag_constants) ? 4u : 0u) | (REXCVAR_GET(mpayne3_native_row_copy) ? 8u : 0u) |
                   (REXCVAR_GET(mpayne3_list_no_yield) ? 16u : 0u);
  g_mp3_fn_mode.store(mode, std::memory_order_relaxed);
  return mode;
}
[[gnu::always_inline]] inline u32 Mp3FnMode() {
  const u32 mode = g_mp3_fn_mode.load(std::memory_order_relaxed);
  return mode ? mode : LatchMp3FnMode();
}
[[gnu::always_inline]] inline u8 *Mp3Raw(uint8_t *base, u32 address) {
#if REX_PLATFORM_WIN32 || (REX_PLATFORM_MAC && defined(__aarch64__))
  return base + address + (address >= 0xE0000000u ? 0x1000u : 0u);  // REX_RAW_ADDR (renut_pch.h)
#else
  return base + address;
#endif
}
// 2026-12-18 (the sync with the ultimate base at 14672d47; tools/tests/card_groups_writers_test.py): through the SDK's
// writer, which zeroes the same cards (those not zero yet, base + page) and, on the Switch, their groups after them
// (port 655's card groups: a card zeroed without its group read as clean, and a cached vertex copy could be drawn stale).
[[gnu::always_inline]] inline void Mp3ClearCards(uint8_t *base, u32 first, u32 last) {
  rex::memory::MarkStoreCardsAt(base, first, last - first + 1u);
}
bool Mp3ConstantFN(PPCContext &ctx, uint8_t *base, u32 first_offset, u32 mask_offset) {
  const u32 device = ctx.r3.u32;
  const u32 src = ctx.r5.u32;
  const u32 count = ctx.r6.u32;
  const u32 r10 = u32((ctx.r4.u32 + first_offset) << 4) + device;
  const u32 dst = r10 & ~0xFu;
  if (count) {
    const u64 bytes = u64(count) * 16u;
    const u64 src_end = u64(src) + bytes, dst_end = u64(dst) + bytes;  // one past
    if (src_end > 0x100000000ull || dst_end > 0x100000000ull || (src < dst_end && dst < src_end) ||
        (src < 0xE0000000u && src_end > 0xE0000000u) || (dst < 0xE0000000u && dst_end > 0xE0000000u)) [[unlikely]]
      return false;
    std::memcpy(Mp3Raw(base, dst), Mp3Raw(base, src), size_t(bytes));
    Mp3ClearCards(base, dst, u32(dst_end - 1));
  }
  const u32 mask_at = device + mask_offset;
  u64 *const word = reinterpret_cast<u64 *>(Mp3Raw(base, mask_at));
  *word = __builtin_bswap64(__builtin_bswap64(*word) | ctx.r7.u64);
  Mp3ClearCards(base, mask_at, mask_at);
  return true;
}
// MPayne3-nx (mpayne3_native_row_copy): sub_82DAC148 (object r3, descriptor r4, 1-based index r5, data r6, row bytes
// r7, rows r8). Its code: back at once when the index is 0 or rows <= 0; k = index - 1; the stride is
// (byte at 0x831812F8 + (byte at *(object + 8) + 24k)) << 4, the destination *(*(descriptor) + 12k + 8); then for each
// row a do-while word loop (lwzu / stwu: the bytes as they are, a store card each) of row-bytes / 4 words from the data,
// which follows on row after row, and the next row's start ((stride - row bytes) >> 2 << 2 past the row's end: with row
// bytes a multiple of 4 and the stride of 16, the row's start plus the stride). Rows go in order (a stride below the
// row bytes lets a row overwrite the last one's tail, as in the loop). false (the recompiled function) for an index of
// 0, rows <= 0, row bytes 0 or not a multiple of 4, ranges past 4 GB, across 0xE0000000, or the data overlapping the
// destination.
[[gnu::always_inline]] inline u32 Mp3Load32(uint8_t *base, u32 address) {
  u32 v;
  std::memcpy(&v, Mp3Raw(base, address), 4);
  return __builtin_bswap32(v);
}
bool Mp3RowCopy(PPCContext &ctx, uint8_t *base) {
  const u32 index = ctx.r5.u32, row_bytes = ctx.r7.u32, src = ctx.r6.u32;
  const int32_t rows = ctx.r8.s32;
  if (index == 0 || rows <= 0 || row_bytes == 0 || (row_bytes & 3u)) [[unlikely]]
    return false;
  const u32 k = index - 1;
  const u32 table = Mp3Load32(base, ctx.r3.u32 + 8u);
  const u32 array = Mp3Load32(base, ctx.r4.u32);
  const u32 size_class = *Mp3Raw(base, table + k * 24u);
  const u32 stride = u32(*Mp3Raw(base, 0x831812F8u + size_class)) << 4;
  const u32 dst = Mp3Load32(base, array + k * 12u + 8u);
  const u64 src_end = u64(src) + u64(u32(rows)) * row_bytes;              // one past
  const u64 dst_end = u64(dst) + u64(u32(rows) - 1u) * stride + row_bytes;  // one past the last row
  if (src_end > 0x100000000ull || dst_end > 0x100000000ull || (src < dst_end && dst < src_end) ||
      (src < 0xE0000000u && src_end > 0xE0000000u) || (dst < 0xE0000000u && dst_end > 0xE0000000u)) [[unlikely]]
    return false;
  u32 d = dst, s = src;
  for (int32_t r = 0; r < rows; ++r, d += stride, s += row_bytes) {
    std::memcpy(Mp3Raw(base, d), Mp3Raw(base, s), row_bytes);
    Mp3ClearCards(base, d, d + row_bytes - 1u);
  }
  return true;
}
}  // namespace
BANJO_RENUT_HOOK_RAW(sub_82DAC148) {  // MPayne3-nx: the game's strided row copy (no N&B counterpart: a game function); reads r3-r8
  if ((Mp3FnMode() & 8u) && banjo::renut_gpu::g_ab_off_plain != 964 && Mp3RowCopy(ctx, base))
    return;
  __imp__sub_82DAC148(ctx, base);
}
// MPayne3-nx (mpayne3_null_texture_marks; console run T, 2026-12-03): D3DDevice_SetTexture 0x83036A00 (device r3,
// sampler r4, texture r5, the fetch tag bit r6: the XDK form; Renut's SetTexture hook is not placed in this port, so it
// runs as the game's code). With a texture it sets the fetch tag (m_Pending[3] |= r6), which the capture counts as a
// mark. Given NULL (its branch at 0x83036B08) it clears the fetch constant's type bits (device + 0x480 + 24 * sampler,
// dword 0: 0x81000002 -> 0x81000000 in run T), stores 0 into the sampler's texture word (device + 0x3278 + 4 * sampler)
// and fences the previous texture, with no tag: run T's 24 logged misses were all these two words. Marked here after
// the original, as Renut's own writes outside the setters are (Touch).
namespace {
std::atomic<int8_t> g_mp3_null_texture_marks{0};
}  // namespace
BANJO_RENUT_HOOK_RAW(sub_83036A00) {  // MPayne3-nx: D3DDevice_SetTexture (no N&B placement: Renut's native SetTexture is not placed here); reads r3-r6
  const u32 device = ctx.r3.u32, sampler = ctx.r4.u32, texture = ctx.r5.u32;
  __imp__sub_83036A00(ctx, base);
  if (texture == 0 && sampler < d3d::kTextureFetchSlots &&
      ::rex::LatchedFlag(g_mp3_null_texture_marks, [] { return bool(REXCVAR_GET(mpayne3_null_texture_marks)); })) {
    const native::Device d = native::DeviceAt(device);
    if (d) {
      d.Touch(native::off::TextureFetch + sampler * 24u);
      d.Touch(native::off::Textures + sampler * 4u);
    }
  }
}
BANJO_RENUT_HOOK_RAW(sub_83031448) {  // MPayne3-nx: N&B sub_83031448, D3DDevice_SetVertexShaderConstantFN: (device r3, first r4, data r5, count r6, mask r7), copies count vectors to device + 0x780 + first * 16 and ors the mask into the vertex pending word; reads r3-r7
  const u32 mode = Mp3FnMode();
  if (mode & 4u) [[unlikely]]
    LogConstantFN("vertex", ctx);
  if ((mode & 2u) && banjo::renut_gpu::g_ab_off_plain != 963 && Mp3ConstantFN(ctx, base, 120, 0))
    return;
  __imp__sub_83031448(ctx, base);
}
BANJO_RENUT_HOOK_RAW(sub_83031520) {  // MPayne3-nx: N&B sub_83031520, D3DDevice_SetPixelShaderConstantFN: as 0x83031448 for the pixel constants (device + 0x1780); RAGE's grcDevice wrapper 0x82DD0B00 tail-calls it with the device at *(0x837D5BD4); reads r3-r7
  const u32 mode = Mp3FnMode();
  if (mode & 4u) [[unlikely]]
    LogConstantFN("pixel", ctx);
  if ((mode & 2u) && banjo::renut_gpu::g_ab_off_plain != 963 && Mp3ConstantFN(ctx, base, 376, 8))
    return;
  __imp__sub_83031520(ctx, base);
}
// MPayne3-nx (mpayne3_list_no_yield, 2026-12-10): sub_82B7F4F0 (r3 an object, r4 an array of list heads) as the
// recompiled function (app/generated/renut_recomp.33.cpp), statement for statement, without the yield before each
// entry. k = the byte at *(0x836B6F38) + 2; the list's head is r4[k - 1] (the word at r4 + 4 * (k - 1)), the next entry
// the word at entry + 4 * k (k read again at each step). Per entry e: unless bit 2 of the word at e + 692 is set, it
// calls sub_82B73DA8(e + 16, r3 + 596) when the word at e + 724 is 0, then sub_82B731C8(e + 16). r28-r31 are C++
// locals in the recompiled function too (non_volatile_as_local), so ctx's are not touched; the frame (r1 - 128, its
// back chain stored as the generated code does with BANJO_GEN_BACK_CHAIN_ELIDE off) is the callees' stack. The skipped
// yield (sub_82C65A30 -> sub_8304EBA8 -> NtYieldExecution) changes no guest memory beyond its own frame below r1; it
// leaves r3 = 1, r10 = 0x40000023, r11 = 0x40000024 (NtYieldExecution returns 0), set here likewise, and it runs the
// renderer's guest block hook (a held draw run published), run here too, so only the yield itself goes.
REX_EXTERN(__imp__sub_82B73DA8);
REX_EXTERN(__imp__sub_82B731C8);
BANJO_RENUT_HOOK_RAW(sub_82B7F4F0) {  // MPayne3-nx: the D3D thread's list walk with a yield per entry (a game function); reads r3, r4
  if (!(Mp3FnMode() & 16u) || banjo::renut_gpu::g_ab_off_plain == 993) {
    __imp__sub_82B7F4F0(ctx, base);
    return;
  }
  const auto load_u32 = [base](u32 ea) -> u32 {
    u32 v;
    std::memcpy(&v, Mp3Raw(base, ea), 4);
    return __builtin_bswap32(v);
  };
  const auto store_u32 = [base](u32 ea, u32 value) {
    const u32 v = __builtin_bswap32(value);
    std::memcpy(Mp3Raw(base, ea), &v, 4);
  };
  const u32 r1_in = ctx.r1.u32;
  ctx.r12.u64 = ctx.lr;
  const u32 frame = r1_in - 128u;
  store_u32(frame, r1_in);  // the frame's back chain
  ctx.r1.u64 = frame;
  constexpr u32 kIndexAt = 0x836B0000u + 28472u;  // lis r29,-31893 (0x836B0000); lwz r11,28472(r29)
  const u64 r28 = ctx.r3.u64;
  u64 k = u64(*Mp3Raw(base, load_u32(kIndexAt) + 2u)) + 1u;
  ctx.r11.u64 = k;
  ctx.r10.u64 = u32(u32(k) << 2);
  u64 r31 = load_u32(ctx.r10.u32 + ctx.r4.u32);
  while (r31 != 0) {
    // The skipped yield's traces (sub_8304EBA8 with the link register's moves, BANJO_GEN_LR_MOVES_ELIDE off): its
    // frame's two words below r1, r12 and lr, r3 = 1, r10 = 0x40000023; r11 is loaded at once below. And the
    // renderer's block hook NtYieldExecution runs first. Not the yield.
    ::rex::kernel::RunGuestBlockHook();
    store_u32(frame - 8u, u32(ctx.lr));
    store_u32(frame - 96u, frame);
    ctx.r12.u64 = u32(ctx.lr);
    ctx.lr = ctx.r12.u64;
    ctx.r3.u64 = 1;
    ctx.r10.u64 = 0x40000023u;
    ctx.r11.u64 = load_u32(u32(r31) + 692u);
    const u64 r30 = r31 + 16u;
    ctx.r10.u64 = (ctx.r11.u32 >> 2) & 1u;
    if (ctx.r10.u32 == 0) {
      ctx.r11.u64 = load_u32(u32(r30) + 708u);
      if (ctx.r11.u32 == 0) {
        ctx.r4.u64 = r28 + 596u;
        ctx.r3.u64 = r30;
        __imp__sub_82B73DA8(ctx, base);
      }
      ctx.r3.u64 = r30;
      __imp__sub_82B731C8(ctx, base);
    }
    k = u64(*Mp3Raw(base, load_u32(kIndexAt) + 2u)) + 2u;
    ctx.r11.u64 = k;
    ctx.r10.u64 = u32(u32(k) << 2);
    r31 = load_u32(ctx.r10.u32 + u32(r31));
  }
  ctx.r1.u64 = r1_in;
}
