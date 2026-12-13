// The parts of a screen whose 2D the CPU composed where the 3D changes nothing: each output pixel its record's
// colour (gfx/records2d.h KR_FINAL), or its place's. records2d.hlsl gives the same there, but on an Adreno 610 at
// 60 ns a texel for all it can do besides; gfx_render.c sort_parts says which parts are these.

#define KD_FN
#include "../gfx/frame.h"
#include "../gfx/records2d.h"

[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> out_screen : register(u0, space1);
ByteAddressBuffer records : register(t0, space0);

cbuffer Params : register(b0, space2) {
    uint from_x;  // the part, DS pixels
    uint from_y;
    uint end_x;
    uint end_y;
    uint scale;   // N
    uint columns; // records a row
    float dots;   // 1 / N
    uint unused;
};

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatched : SV_DispatchThreadID)
{
    const uint2 texel = dispatched.xy + uint2(from_x, from_y) * scale;
    const uint2 dot = uint2((float2(texel) + 0.5f) * dots);
    if (dot.x >= end_x || dot.y >= end_y) {
        return;
    }
    uint2 w = records.Load2((dot.y * columns + dot.x) * 16u);
    if ((w.x >> KR_KIND_SHIFT) == KR_PLACES) {
        const uint2 place = texel - dot * scale;
        w = records.Load2((w.y + place.y * scale + place.x) * 16u);
    }
    out_screen[texel] = float4((float)(w.y & 255u), (float)((w.y >> 8) & 255u), (float)((w.y >> 16) & 255u),
                               (float)(w.y >> 24)) / 255.0f;
}
