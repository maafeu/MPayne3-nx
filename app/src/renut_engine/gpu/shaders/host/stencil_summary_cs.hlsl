// MPayne3-nx (2026-12-03, mpayne3_restore_summary_compute): the adaptive EDRAM depth restore's summary in one compute
// dispatch, in place of stencil_summary_ps.hlsl's three levels (each a pass with few threads looping over their texels,
// and a barrier after each: 3.3 ms a restore on the console, run H). Each thread takes 2 x 2 depth pixels of the restore's
// rectangle and the stencil byte of the colour texel depth_restore_ps.hlsl reads for each (the same texel: the same
// half-tile swap, the same rounding; the restore's translate is 0). The group ORs its threads' bits in shared memory and
// one thread ORs the group's into the buffer: bits 0-7 the OR of the bytes, bits 8-15 the OR of their complements (the
// complement of their AND), as the summary texel's R and G hold them. render/draw.cpp copies that word into the summary
// texel that restore_select_vs.hlsl reads.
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
    uint pad0;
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
    [unroll] for (uint j = 0u; j < 2u; ++j)
    {
        [unroll] for (uint i = 0u; i < 2u; ++i)
        {
            const uint x = id.x * 2u + i;
            const uint y = id.y * 2u + j;
            if (x < g_Push.width && y < g_Push.height)
            {
                const float4 c = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(
                    int3(SwapHalfTile(int(x)), int(y), 0));
                const uint s = uint(round(saturate(c.x) * 255.0));
                bits |= s | ((~s & 0xFFu) << 8);
            }
        }
    }
    if (bits != 0u)
        InterlockedOr(g_Bits, bits);
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0u && g_Bits != 0u)
        g_Summary.InterlockedOr(g_Push.destOffset, g_Bits);
}
