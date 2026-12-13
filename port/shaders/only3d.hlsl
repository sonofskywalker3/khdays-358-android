// The parts of a screen, or of the one-screen picture, where nothing but the 3D shows (gfx/only3d.h): a texel of the
// 3D, and the backdrop where it has none. Every other part is records2d.hlsl's or onescreen.hlsl's, which an
// Adreno 610 takes 60 ns a texel for; gfx_render.c says which parts are these.

#define KD_FN
#include "../gfx/frame.h"
#include "../gfx/only3d.h"

[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> out_picture : register(u0, space1);
[[vk::image_format("r32ui")]] RWTexture2D<uint> color3d : register(u1, space1); // the 3D's colour (read only)

#if defined(ONLY3D_BEHIND)
[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> behind : register(u2, space1); // (read only)
#endif

cbuffer Params : register(b0, space2) {
    uint origin_x; // the texel the dispatch starts at
    uint origin_y;
    uint end_x;    // the part's right and bottom edges, texels
    uint end_y;
    uint offset_x; // the 3D's texels left of the picture's first
    uint shrink;   // the picture's texels to one of the 3D's, each way
    uint form;     // KT_*
    uint fine;
    uint blends;
    uint under;
    uint master;
    uint unused;
};

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatched : SV_DispatchThreadID)
{
    const uint2 at = dispatched.xy + uint2(origin_x, origin_y);
    if (at.x >= end_x || at.y >= end_y) {
        return;
    }
#if defined(ONLY3D_BEHIND)
    const uint3 b = (uint3)(behind[at].rgb * 255.0f + 0.5f);
    const uint below = b.x | b.y << 8 | b.z << 16;
#else
    const uint below = under;
#endif
    const uint c = kt_colour(form, fine, blends, below, master, color3d[uint2(offset_x + at.x / shrink, at.y / shrink)]);
    out_picture[at] = float4((float)(c & 255u), (float)((c >> 8) & 255u), (float)((c >> 16) & 255u), (float)(c >> 24)) / 255.0f;
}
