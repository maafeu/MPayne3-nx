// MPayne3-nx (2026-12-03, mpayne3_restore_stencil_adaptive): one level of the summary of the stencil bytes an EDRAM depth
// restore is about to write (render/draw.cpp, RestoreStencilSummaryLocked). Output pixel p covers a block of
// g_Push.param1 x g_Push.param1 cells of the level below, from cell p * param1; cells outside g_Push.translate (the level
// below's size) are left out. It stores two bytes: R the OR of the cells' stencil bytes, G the OR of their complements
// (the complement of their AND). Both start at 0, so a block with no cell gives 0, 0 and changes no OR above it.
//   level 0 (g_Push.param0 == 0): the cells are the depth pixels of the restore's rectangle (0, 0, w, h), and a cell's
//     byte is the low byte of the colour texel depth_restore_ps.hlsl reads for that pixel: the same texel (the same
//     half-tile swap, g_Push.scale.x the render scale; the restore's translate is 0) and the same rounding
//   level 1 and up (g_Push.param0 == 1): the cells are texels of the level below, R and G as it stored them
// The last level is one texel, read by restore_select_vs.hlsl.
#include "utility.hlsli"

// depth_restore_ps.hlsl's SwapHalfTile (port 428), the same arithmetic.
int SwapHalfTile(int host_x)
{
    const float scale = max(g_Push.scale.x, 1e-3);
    const int guest = int(floor((float(host_x) + 0.5) / scale));
    const int swapped = (guest % 80) < 40 ? guest + 40 : guest - 40;
    return host_x + int(round(float(swapped - guest) * scale));
}

float4 main(float4 position : SV_Position) : SV_Target0
{
    const uint block = uint(g_Push.param1);
    const uint2 size = uint2(g_Push.translate);
    const uint2 first = uint2(position.xy) * block;
    const bool words = g_Push.param0 == 0.0;
    uint ors = 0u;
    uint nands = 0u;
    [loop] for (uint j = 0u; j < block; ++j)
    {
        const uint y = first.y + j;
        if (y >= size.y)
            break;
        [loop] for (uint i = 0u; i < block; ++i)
        {
            const uint x = first.x + i;
            if (x >= size.x)
                break;
            if (words)
            {
                const float4 c = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(
                    int3(SwapHalfTile(int(x)), int(y), 0));
                const uint s = uint(round(saturate(c.x) * 255.0));
                ors |= s;
                nands |= ~s & 0xFFu;
            }
            else
            {
                const float4 c = g_Textures[NonUniformResourceIndex(g_Push.textureIndex)].Load(int3(int(x), int(y), 0));
                ors |= uint(round(saturate(c.x) * 255.0));
                nands |= uint(round(saturate(c.y) * 255.0));
            }
        }
    }
    return float4(float(ors) / 255.0, float(nands) / 255.0, 0.0, 0.0);
}
