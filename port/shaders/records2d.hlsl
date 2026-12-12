// A screen whose 2D the CPU composed, the 3D put in (gfx/records2d.h): a thread an output pixel takes its DS pixel's
// record -- or, where the places in it differ, its own -- and finishes it with the 3D there, as compose2d.hlsl would
// have. For cards whose compute is too slow for compose2d.hlsl (gfx_render.c `cpu_2d`).

#include "../gfx/frame.h"
#define KD_FN
#include "../gfx/records2d.h"

[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> out_screen : register(u0, space1);
// the 3D's targets and the HUD's 3D drawn apart, as compose2d.hlsl reads them (read only)
[[vk::image_format("r32ui")]] RWTexture2D<uint> color3d : register(u1, space1);
[[vk::image_format("r32ui")]] RWTexture2D<uint> attr3d : register(u2, space1);
[[vk::image_format("r32ui")]] RWTexture2D<uint> hud_color3d : register(u3, space1);
[[vk::image_format("r32ui")]] RWTexture2D<uint> hud_attr3d : register(u4, space1);
ByteAddressBuffer records : register(t0, space0);

// compose2d.hlsl's own block, as its pass for this screen is given it (b0): N, the 3D's scale, offset and finishing
#include "compose2d_params.hlsli"

cbuffer Records : register(b1, space2) {
    uint dots_w;  // the part's right and bottom edges, DS pixels
    uint dots_h;
    uint from_x;  // the DS pixel the dispatch starts at
    uint from_y;
    uint columns; // records a row
    uint desc_flags; // the description's, as the CPU composed it
    uint desc_blend;
    uint desc_coef;
    uint desc_master;
    uint desc_backdrop;
    uint desc_hofs3d;
    uint desc_wide;
};

#define FINISH3D_SCALED
#include "finish3d.hlsli"
#include "raster3d_at.hlsli"

float4 bytes_of(uint c)
{
    return float4((float)(c & 255u), (float)((c >> 8) & 255u), (float)((c >> 16) & 255u), (float)(c >> 24)) / 255.0f;
}

[numthreads(8, 8, 1)]
void cs_main(uint3 dispatched : SV_DispatchThreadID)
{
    const uint2 texel = dispatched.xy + uint2(from_x, from_y) * scale;
    const uint2 dot = texel / scale, in_dot = texel % scale;
    if (dot.x >= dots_w || dot.y >= dots_h) {
        return;
    }
    uint4 w = records.Load4((dot.y * columns + dot.x) * 16u);
    if ((w.x >> KR_KIND_SHIFT) == KR_PLACES) {
        w = records.Load4((w.y + in_dot.y * scale + in_dot.x) * 16u);
    }
    if ((w.x >> KR_KIND_SHIFT) == KR_FINAL) {
        out_screen[texel] = bytes_of(w.y);
        return;
    }
    KdRecord r;
    r.word[0] = w.x;
    r.word[1] = w.y;
    r.word[2] = w.z;
    r.word[3] = w.w;
    // the 3D's column as kd_pixel reads it, or kd_pixel_wide in its wider target
    uint column;
    bool in3d;
    if (desc_wide != 0u) {
        const int target = (int)dot.x + (desc_hofs3d < 256u ? (int)desc_hofs3d : (int)desc_hofs3d - 512);
        column = (uint)target;
        in3d = target >= 0 && target < 256 + 2 * (int)desc_wide;
    } else {
        column = (dot.x + desc_hofs3d) & 511u;
        in3d = column < 256u;
    }
    const uint p3 = in3d ? raster3d_at(column, (int)dot.y, in_dot.x, in_dot.y) : 0u;
    const uint c = kd_record_colour(desc_flags, desc_blend, desc_coef, desc_master, desc_backdrop, r, p3, in3d ? 1u : 0u);
    if ((desc_flags & KDF_SPLIT) != 0u) {
        out_screen[texel] = bytes_of(c);
    } else if ((desc_flags & KDF_FINE) != 0u) {
        out_screen[texel] = bytes_of(c | 0xff000000u);
    } else {
        out_screen[texel] = bytes_of(0xff000000u | (c & 0x3f3f3fu) << 2 | ((c >> 4) & 0x030303u));
    }
}
