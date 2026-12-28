// MPayne3-nx (2026-12-04, mpayne3_restore_stencil_histogram): a diagnostic. For the adaptive EDRAM depth restore's
// rectangle, the count of each stencil byte among the words whose 24 depth bits are 0 (bins 0-255) and among the others
// (bins 256-511), from the same texels depth_restore_ps.hlsl reads (the same half-tile swap and rounding as
// stencil_classes_cs.hlsl). It shows what mpayne3_restore_stencil_by_depth's check sees; it draws nothing.
//   set 0 : bindless Texture2D table (t0, space0)
//   set 1 : RWByteAddressBuffer      (u0, space1), the counts (512 words at destOffset, zeroed before the dispatch)
//   push  : StencilSummaryPush       (b0, space2), in target_readback_cs's layout (clearOffset unused)

struct StencilSummaryPush
{
    uint textureIndex;  // the words: the colour target the restore reads
    uint width;         // the restore's rectangle (host pixels from 0, 0)
    uint height;
    uint scaleBits;     // asuint(the render scale the half-tile swap takes: depth_restore_ps.hlsl's g_Push.scale.x)
    uint destOffset;    // bytes: this restore's 512 counts
    uint clearOffset;   // unused
    uint pad0;
    uint pad1;
};

#ifdef __spirv__
[[vk::push_constant]] ConstantBuffer<StencilSummaryPush> g_Push;
#else
ConstantBuffer<StencilSummaryPush> g_Push : register(b0, space2);
#endif

Texture2D<float4> g_Textures[] : register(t0, space0);
RWByteAddressBuffer g_Counts : register(u0, space1);

groupshared uint g_Hist[512];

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
    g_Hist[gi] = 0u;
    g_Hist[gi + 256u] = 0u;
    GroupMemoryBarrierWithGroupSync();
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
                const uint4 b = uint4(round(saturate(c) * 255.0));
                const uint bin = ((b.y | b.z | b.w) == 0u ? 0u : 256u) + (b.x & 0xFFu);
                InterlockedAdd(g_Hist[bin], 1u);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (g_Hist[gi] != 0u)
        g_Counts.InterlockedAdd(g_Push.destOffset + gi * 4u, g_Hist[gi]);
    if (g_Hist[gi + 256u] != 0u)
        g_Counts.InterlockedAdd(g_Push.destOffset + (gi + 256u) * 4u, g_Hist[gi + 256u]);
}
