// MPayne3-nx (2026-12-04, mpayne3_restore_stencil_by_depth): the adaptive EDRAM depth restore's summary with the stencil
// bytes split by the depth they come with. For each colour texel the restore reads (the same texel depth_restore_ps.hlsl
// reads for a depth pixel: the same half-tile swap and rounding; the restore's translate is 0) the word is
// b.x | b.y << 8 | b.z << 16 | b.w << 24: the stencil byte b.x and the 24 depth bits b.y..b.w, which the restore turns into
// a depth of exactly 0.0 when all three bytes are 0 and into a depth above 0.0 otherwise (DecodeFloat20e4 or the unorm
// form). The word this dispatch ORs into has four bytes, as the summary texel's R, G, B, A:
//   bits  0- 7: the OR of the stencil bytes of the texels whose depth bits are 0
//   bits  8-15: the OR of their complements
//   bits 16-23: the OR of the stencil bytes of the other texels
//   bits 24-31: the OR of their complements
// R | B and G | A are stencil_summary_cs.hlsl's two bytes (restore_select_vs.hlsl takes them so for the passes it had);
// a group of texels whose OR and complements' OR share no bit holds one stencil value (its OR), or none (both 0).
// Each thread takes 2 x 2 depth pixels and the group ORs its threads' words in shared memory, as stencil_summary_cs.hlsl
// (run BD_ab's 4 x 4 pixels a thread with a tree of barriers cost 0.67 ms a restore on the console against its 0.44).
// The bytes are depth_restore_ps.hlsl's (the same rounding), so "depth bits 0" is exactly where it writes a depth of 0.0.
// noSwap: the CPU sets it when the half-tile swap maps the rectangle's columns onto themselves (scale 1.0 and a width of
// whole 80-pixel tiles: x + 40 or x - 40 in each tile), so the swapped texels are the same set and the OR the same; the
// swap is then not computed.
//   set 0 : bindless Texture2D table (t0, space0)
//   set 1 : RWByteAddressBuffer      (u0, space1), the summary words
//   push  : StencilSummaryPush       (b0, space2), in target_readback_cs's layout
// The word at destOffset starts at 0 (the dispatch before zeroed it); this dispatch zeroes the one at clearOffset for the
// next restore (a different word: nothing in this dispatch reads or ORs it).

struct StencilSummaryPush
{
    uint textureIndex;  // the words: the colour target the restore reads
    uint width;         // the restore's rectangle (host pixels from 0, 0)
    uint height;
    uint scaleBits;     // asuint(the render scale the half-tile swap takes: depth_restore_ps.hlsl's g_Push.scale.x)
    uint destOffset;    // bytes: this restore's summary word
    uint clearOffset;   // bytes: the next restore's summary word, zeroed here
    uint noSwap;        // 1: the swap is a permutation of the rectangle's columns (see above)
    uint pad1;
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<StencilSummaryPush> g_Push;
#else
ConstantBuffer<StencilSummaryPush> g_Push : register(b0, space2);
#endif

Texture2D<float4> g_Textures[] : register(t0, space0);
RWByteAddressBuffer g_Summary : register(u0, space1);

groupshared uint g_Bits;

// depth_restore_ps.hlsl's SwapHalfTile (port 428), the same arithmetic.
int SwapHalfTile(int host_x)
{
    const float scale = max(asfloat(g_Push.scaleBits), 1e-3);
    const int guest = int(floor((float(host_x) + 0.5) / scale));
    const int swapped = (guest % 80) < 40 ? guest + 40 : guest - 40;
    return host_x + int(round(float(swapped - guest) * scale));
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex)
{
    if (gi == 0u)
        g_Bits = 0u;
    if (all(id == uint3(0u, 0u, 0u)))
        g_Summary.Store(g_Push.clearOffset, 0u);
    GroupMemoryBarrierWithGroupSync();
    uint bits = 0u;
    [unroll] for (uint i = 0u; i < 2u; ++i)
    {
        const uint x = id.x * 2u + i;
        if (x < g_Push.width)
        {
            const int sx = g_Push.noSwap != 0u ? int(x) : SwapHalfTile(int(x));
            [unroll] for (uint j = 0u; j < 2u; ++j)
            {
                const uint y = id.y * 2u + j;
                if (y < g_Push.height)
                {
                    const float4 c = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(int3(sx, int(y), 0));
                    const uint4 b = uint4(round(saturate(c) * 255.0));  // depth_restore_ps.hlsl's bytes
                    const uint s = b.x | ((~b.x & 0xFFu) << 8);
                    bits |= (b.y | b.z | b.w) == 0u ? s : (s << 16);
                }
            }
        }
    }
    if (bits != 0u)
        InterlockedOr(g_Bits, bits);
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0u && g_Bits != 0u)
        g_Summary.InterlockedOr(g_Push.destOffset, g_Bits);
}
