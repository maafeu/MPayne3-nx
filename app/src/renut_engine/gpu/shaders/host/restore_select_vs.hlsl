// MPayne3-nx (2026-12-03, mpayne3_restore_stencil_adaptive): present_vs.hlsl's fullscreen triangle for the EDRAM depth
// restore's passes, each drawn only when the stencil summary says it changes something (stencil_summary_ps.hlsl, its
// last level: one texel at slot g_Push.samplerIndex, R the OR of the stencil bytes the restore writes, G the OR of their
// complements). A pass not drawn has its three corners at one point outside the view: nothing is rasterized.
//   g_Push.scale.y 1: the depth pass that starts the stencil at 00; 2: the one that starts it at FF (exactly one of the
//                     two is drawn)
//                  3: a set pass, bit -param1 - 1 (writes 1 where the word's bit is set): drawn from 00, for a bit set
//                     at some pixel
//                  4: a clear pass, bit -param1 - 9 (writes 0 where the word's bit is clear): drawn from FF, for a bit
//                     clear at some pixel
// The start is the one with fewer passes (from 00 one a bit in the OR, from FF one a bit in the complements' OR). From 00
// a bit set at no pixel stays 0, from FF a bit set at every pixel stays 1, and every other bit gets its pass: either way
// the stencil ends equal to the words' low byte at every pixel, as port 442's eight passes leave it.
#include "utility.hlsli"

struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

VSOutput main(uint vertexId : SV_VertexID)
{
    VSOutput output;
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    output.position = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    output.uv = uv;
    const float4 summary = g_Textures[NonUniformResourceIndex(g_Push.samplerIndex)].Load(int3(0, 0, 0));
    const uint4 q = uint4(round(saturate(summary) * 255.0));
    // MPayne3-nx (2026-12-04, mpayne3_restore_stencil_by_depth): g_Push.scale.y is kind | A << 4 | B << 12 there, with
    // kind 8 + the kinds above, 13 or 14; the texel is stencil_classes_cs.hlsl's (R, G the stencil of the texels whose
    // depth bits are 0, B, A the others'), so the passes above take R | B and G | A. "Fast" when every texel whose depth
    // bits are 0 has stencil A and every other texel B (a group with no texels: both its bytes 0): then
    //                  13: the depth pass that starts the stencil at A (drawn instead of 9 / 10)
    //                  14: the pass that writes B where the depth just written is above 0.0 (drawn after 13)
    // and none of 9-12 is drawn: the stencil ends A where the word's depth bits are 0 and B elsewhere, as the words'
    // low bytes are then. Otherwise 13 and 14 are not drawn and 9-12 are 1-4.
    const uint code = uint(g_Push.scale.y);
    const bool classes = (code & 15u) >= 8u;
    const uint kind = classes ? (code & 15u) - 8u : code;
    const uint ors = classes ? (q.x | q.z) : q.x;
    const uint nands = classes ? (q.y | q.w) : q.y;
    bool fast = false;
    if (classes)
    {
        const uint a = (code >> 4) & 0xFFu;
        const uint b = (code >> 12) & 0xFFu;
        const bool zero_ok = (q.x == 0u && q.y == 0u) || (q.x == a && q.y == (~a & 0xFFu));
        const bool other_ok = (q.z == 0u && q.w == 0u) || (q.z == b && q.w == (~b & 0xFFu));
        fast = zero_ok && other_ok;
    }
    const bool from_ff = countbits(nands) < countbits(ors);
    bool draw;
    if (kind == 5u || kind == 6u)
        draw = fast;
    else if (fast)
        draw = false;
    else if (kind == 1u)
        draw = !from_ff;
    else if (kind == 2u)
        draw = from_ff;
    else if (kind == 3u)
        draw = !from_ff && ((ors >> (uint(-g_Push.param1 - 1.0) & 7u)) & 1u) != 0u;
    else
        draw = from_ff && ((nands >> (uint(-g_Push.param1 - 9.0) & 7u)) & 1u) != 0u;
    if (!draw)
        output.position = float4(-2.0, -2.0, 0.0, 1.0);
    return output;
}
