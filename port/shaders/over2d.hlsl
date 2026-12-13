// The parts of a screen whose 2D the CPU composed where the 3D lies over one plain colour of the 2D (gfx/only3d.h
// kt_over) or changes nothing: a menu's panels under the 3D of its model. records2d.hlsl gives the same there at
// 60 ns a texel on an Adreno 610; gfx_render.c sort_parts says which parts are these.

#define KD_FN
#include "../gfx/frame.h"
#include "../gfx/records2d.h"
#include "../gfx/only3d.h"

[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> out_screen : register(u0, space1);
[[vk::image_format("r32ui")]] RWTexture2D<uint> color3d : register(u1, space1); // the 3D's colour (read only)
ByteAddressBuffer records : register(t0, space0);

cbuffer Params : register(b0, space2) {
    uint from_x;   // the part, DS pixels
    uint from_y;
    uint end_x;
    uint end_y;
    uint scale;    // N
    uint columns;  // records a row
    float dots;    // 1 / N
    uint form;     // KT_SCREEN or KT_SPLIT
    uint fine;
    uint blendw;   // the description's
    uint master;
    uint offset_x; // the 3D's texels left of the screen's first
    float texels;  // the 3D's texels to one of the screen's
    uint moved;    // the 3D moved left by so many of its texels,
    uint wrap;     // in columns that start again after as many (0: not moved), the first half of them the 3D's
    uint unused;
};

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatched : SV_DispatchThreadID)
{
    const uint2 texel = dispatched.xy + uint2(from_x, from_y) * scale;
    const uint2 dot = uint2((float2(texel) + 0.5f) * dots);
    uint c;
    if (dot.x >= end_x || dot.y >= end_y) {
        return;
    }
    uint2 w = records.Load2((dot.y * columns + dot.x) * 16u);
    if ((w.x >> KR_KIND_SHIFT) == KR_PLACES) {
        const uint2 place = texel - dot * scale;
        w = records.Load2((w.y + place.y * scale + place.x) * 16u);
    }
    c = w.y;
    if ((w.x >> KR_KIND_SHIFT) != KR_FINAL) {
        uint2 at = uint2((float2(texel) + 0.5f) * texels);
        uint p3 = 0u;
        if (wrap != 0u) {
            at.x += moved;
            at.x -= at.x >= wrap ? wrap : 0u;
        }
        if (wrap == 0u || at.x < wrap / 2u) {
            p3 = color3d[uint2(offset_x + at.x, at.y)];
        }
        c = kt_over(form, fine, blendw, (w.x >> KR_LAYERS) & 7u, w.y, master, p3);
    }
    out_screen[texel] = float4((float)(c & 255u), (float)((c >> 8) & 255u), (float)((c >> 16) & 255u), (float)(c >> 24)) / 255.0f;
}
