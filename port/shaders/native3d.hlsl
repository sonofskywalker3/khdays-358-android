// The 3D list drawn by the graphics card's own rasterizer (docs/RENDERING.md, "The native 3D"): each
// polygon a fan of triangles, its pixels coloured by gpu3d.c's rules (g3d_polygon.hlsli) and kept in six
// targets that native3d_pack.hlsl turns into raster3d.hlsl's two:
//   0 RGBA8     the colour, each translucent pixel blended over what was there (rgb), and how much of the
//               first translucent colour drawn over an empty pixel still shows (a): the DS gives an empty
//               pixel (alpha 0) that colour whole, which the pack adds back from target 1
//   1 RGBA8     that first colour (rgb), and whether there is one (a)
//   2 RGBA8     the fog bit (r), where the pixel takes it (a)
//   3 RGBA8     the opaque polygon ID / 255 (r) and the edge bit (g), where an opaque pixel is drawn (a)
//   4 RGBA8     translucent (r), shown over the 2D (g), the clip volumes' owner drawn last (b), the alpha / 31
//               (a: the largest drawn)
//   5 R32_UINT  the depth, 24 bits, where the depth buffer takes it
// A picture writes 1, 2, 3 and 5 only when what finishes it reads them (gpu_native3d.c OUT_*). The stencil
// holds the ID of the last polygon drawn (bits 0-5), whether it was translucent (6) and the shadow masks'
// bit (7). The host draws the polygons in the list's order (gpu_native3d.c), after the list's clip volumes
// (native3d_clip.hlsl), which this shader reads to leave out what lies inside them.

#if defined(STAGE_VS)
ByteAddressBuffer polys : register(t0, space0);
ByteAddressBuffer verts : register(t1, space0);
ByteAddressBuffer vram : register(t2, space0);
ByteAddressBuffer hd : register(t3, space0);
#elif defined(NATIVE3D_PLAIN)
// (the decoded textures, gpu/texture_atlas.h, read with Load: the sampler is what Vulkan's and SDL's binding carries)
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] Texture2D<float4> atlas : register(t0, space2);
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] SamplerState unused : register(s0, space2);
ByteAddressBuffer polys : register(t1, space2); // (named by g3d_list.hlsli's functions; kept in place, ps_main)
ByteAddressBuffer verts : register(t2, space2);
ByteAddressBuffer vram : register(t3, space2); // (not read: the slot before `hd`, as the pass binds them)
ByteAddressBuffer hd : register(t4, space2);   // the replacements (host/render/gpu_hd.h): native3d_plain_hd.hlsl's
#define G3D_PLAIN
#else
// (after native3d_clip_at.hlsli's two textures: SDL's order, the textures then the buffers)
ByteAddressBuffer polys : register(t2, space2);
ByteAddressBuffer verts : register(t3, space2);
ByteAddressBuffer vram : register(t4, space2); // the texture slots (512 KB), then the palette slots (96 KB)
ByteAddressBuffer hd : register(t5, space2);   // the replacements (host/render/gpu_hd.h)
ByteAddressBuffer shadow_mask : register(t6, space2); // the character shadows' masks (gfx/character_shadow.h)
#endif

#include "native3d_params.hlsli"
#if !defined(NATIVE3D_PLAIN)
#include "native3d_clip_at.hlsli"
#endif
#include "g3d_vram.hlsli"
#include "g3d_polygon.hlsli"

struct Corner {
    float4 position : SV_Position;
    float4 shade : COLOR0;                     // the vertex colour (0-63 a channel), a mod's vertex alpha
    float2 st : TEXCOORD0;                     // the texture coordinates, 16ths of a texel
    float w : TEXCOORD1;                       // the DS's w, perspective-correct as its interpolation
    noperspective float z : TEXCOORD2;         // z over w, linear over the screen
    nointerpolation uint polygon : TEXCOORD3;  // its index in the list, which of its pixels drawn (bits 30-31)
    nointerpolation uint art : TEXCOORD4;      // pixel_art(p): smoothing leaves it sharp
    nointerpolation int4 texels : TEXCOORD5;   // polygon_texels(p)
    nointerpolation uint4 own : TEXCOORD6;     // the polygon's attr, tex, flags and its texture's place in the
                                               // decoded ones (gpu_native3d.c), for native3d_plain.hlsl
    nointerpolation int hd : TEXCOORD7;        // its replacement texture (-1: none), for native3d_plain.hlsl
};

#if defined(STAGE_VS)
// A triangle's corner (`c`: a vertex, its polygon with which of its pixels the draw takes: 0 all, 1 the
// opaque ones, 2 the translucent ones). The DS's coordinates are the target's at N x, from
// column origin_x: the clip space's, w the DS's own, so the card interpolates colours and coordinates as
// the DS does.
Corner vs_main(uint2 c : TEXCOORD0)
{
    const Vertex v = vertex_at((int)c.x);
    const Polygon p = polygon_at(c.y & 0x3fffffffu);
    const bool smoothing = (smooth & 1u) != 0u && ((p.tex >> 26) & 7u) != 0u;
    Corner o;
    // the depth as the DS's Z buffer has it, over 2^24: z * 2^23 + 0x7ffe00 (depth_of), for native3d_z.hlsl
    const float depth = clamp(v.z * 0.5f + 8388096.0f / 16777216.0f, 0.0f, 1.0f);
    o.position = float4((v.x * to_clip.x + to_clip.y) * v.w, (v.y * to_clip.z + to_clip.w) * v.w, depth * v.w, v.w);
    o.shade = float4(v.r, v.g, v.b, v.a);
    o.st = float2(v.s, v.t);
    o.w = v.w;
    o.z = v.z;
    o.polygon = c.y;
    o.art = smoothing && p.replacement < 0 && pixel_art(p) ? 1u : 0u;
    o.texels = smoothing ? polygon_texels(p) : int4(0, 0, 0, 0);
    o.own = uint4(p.attr, p.tex, (uint)p.flags, p.shadow);
    o.hd = p.replacement;
    return o;
}
#endif

#if !defined(NATIVE3D_PLAIN)
// Whether the target's pixel at `at` (its centre) is on polygon p's edge as raster3d.hlsl's cover()
// finds it: the first or last of its row in the polygon, or in the polygon's first or last row.
uint edge_at(Polygon p, float2 at)
{
    const float n = (float)scale;
    const int x = (int)floor(at.x), y = (int)floor(at.y);
    int y0 = (int)ceil(p.ymin * n - 0.5f), y1 = (int)ceil(p.ymax * n - 0.5f) - 1;
    float xl = 1e9f, xr = -1e9f;
    if (y1 < y0) {
        return 1u; // flatter than a pixel row: one row, all edge
    }
    if (y == max(y0, 0) || y == min(y1, (int)height - 1)) {
        return 1u;
    }
    {
        const float cy = (float)y + 0.5f;
        for (int i = 0; i < p.count; ++i) {
            const Vertex va = vertex_at(p.first + i), vb = vertex_at(p.first + (i + 1) % p.count);
            const float ay = va.y * n, by = vb.y * n;
            const float ax = (va.x - (float)origin_x) * n, bx = (vb.x - (float)origin_x) * n;
            if (ay == by || cy < min(ay, by) || cy > max(ay, by)) {
                continue;
            }
            {
                const float ex = ax + (bx - ax) * ((cy - ay) / (by - ay));
                xl = min(xl, ex);
                xr = max(xr, ex);
            }
        }
    }
    {
        const int x0 = (int)ceil(xl - 0.5f);
        const int x1 = max((int)ceil(xr - 0.5f) - 1, x0);
        return x == x0 || x == x1 ? 1u : 0u;
    }
}
#endif

// gfx/g3d.h's HUD, sequence, marker and clip volume owner flags: never left out by a clip volume
static const uint G3D_UNCLIPPED = 0x61u | 0x40000000u;

struct Targets {
    float4 colour : SV_Target0;
    float4 first : SV_Target1;
    float4 fog : SV_Target2;
    float4 opaque : SV_Target3;
    float4 flags : SV_Target4;
    float depth24 : SV_Target5; // a whole number of 24 bits, exact in a float (gpu_native3d.c formats)
#if !defined(NATIVE3D_RASTER_DEPTH)
    float depth : SV_Depth;
#endif
};

// One pixel of a polygon (raster3d.hlsl plot): its depth (the depth buffer's test is the DS's, the
// stencil's its polygon ID and shadow rules), its colour and what it leaves in each target. The
// blending is the targets' (gpu_raster3d.c polygon_pipeline).
Targets ps_main(Corner i)
{
    const float2 st = i.st / 16.0f;
#if defined(NATIVE3D_PLAIN)
    // the polygon's words from its corners, and only what such a polygon needs (native3d_plain.hlsl)
    Polygon p = (Polygon)0;
    p.attr = i.own.x;
    p.tex = i.own.y;
    p.flags = (int)i.own.z;
    p.shadow = i.own.w;
#if defined(NATIVE3D_PLAIN_HD)
    const float footprint = max(length(ddx(st)), length(ddy(st))); // texels a pixel spans (a replacement's level)
    p.replacement = i.hd;
    if (i.hd < -1) {
        // never: keeps the three buffers before `hd` in the shader, so that every backend's compiler gives `hd`
        // the fourth storage buffer's slot as the pass binds it (SPIRV-Cross numbers Metal's buffers from those
        // left, and would move it)
        p.attr ^= polys.Load(0u) ^ verts.Load(0u) ^ vram.Load(0u);
    }
#else
    // none: the replacements' code left out (on an Adreno 610 it slowed the plain polygons that have none)
    const float footprint = 0.0f;
    p.replacement = -1;
#endif
#else
    const float footprint = max(length(ddx(st)), length(ddy(st))); // texels a pixel spans
    const Polygon p = polygon_at(i.polygon & 0x3fffffffu);
#endif
    const uint pixels = i.polygon >> 30;
    const uint mode = (p.attr >> 4) & 3u, id = (p.attr >> 24) & 63u;
    const uint depth = depth_of(i.z, i.w, (swap_params >> 1) & 1u);
#if defined(NATIVE3D_PLAIN)
    const uint edge = 0u;
#else
    const bool edges = (disp3dcnt & 0x20u) != 0u || ((p.attr >> 16) & 31u) == 0u;
    const uint edge = edges ? edge_at(p, i.position.xy) : 0u;
#endif
    const int alpha = polygon_alpha(p, i.shade.w, edge);
    Targets o = (Targets)0;
#if !defined(NATIVE3D_SOLID)
    if (alpha == 0) {
        discard;
    }
#endif
#if !defined(NATIVE3D_PLAIN)
    // a clip volume showing here (docs/RENDERING.md, "Clip volumes"): what is not its owner's, the HUD's, a
    // sequence or a marker is left out inside the volume and behind it
    if (((uint)p.flags & G3D_UNCLIPPED) == 0u) {
        float near;
        if (clip_volume_at(i.position.xy, near) && (float)depth > near) {
            discard;
        }
    }
#endif
#if !defined(STAGE_VS) && !defined(NATIVE3D_PLAIN)
    // an enhanced character shadow's receiver (raster3d.hlsl plot): the shade over the colour by the caster's
    // mask here, and nothing else of the pixel. The pipeline keeps it to the receiving polygon's pixels: the
    // depth test "equal", the stencil the opaque polygon ID, once a pixel (gpu_native3d.c STENCIL_RECEIVER)
    if (((uint)p.flags & 0x10000u) != 0u) {
        const bool sprite = ((uint)p.flags & 0x100u) != 0u;
        const float2 uv = st - 0.5f;
        const int2 q = (int2)floor(uv);
        const float2 f = frac(uv);
        const uint base = p.shadow * 128u * 128u;
        const float cmax = fine != 0u ? 255.0f : 63.0f;
        float coverage = 0.0f;
        float3 shade = i.shade.xyz * (fine != 0u ? 255.0f / 63.0f : 1.0f);
        float share;
        for (int k = 0; k < 4; ++k) {
            const int2 a = q + int2(k & 1, k >> 1);
            if (any(a < 0) || any(a >= 128)) {
                continue;
            }
            coverage += (float)shadow_mask.Load((base + (uint)a.y * 128u + (uint)a.x) * 4u) *
                        ((k & 1) != 0 ? f.x : 1.0f - f.x) * ((k >> 1) != 0 ? f.y : 1.0f - f.y) / 255.0f;
        }
        share = coverage * (float)((p.attr >> 16) & 31u) / 31.0f;
        if (sprite && ((p.tex >> 26) & 7u) != 0u) {
            int4 tint;
            if (p.replacement >= 0) {
                const uint4 e = hd.Load4((uint)p.replacement * 16u);
                tint = hd_at(e, (int)(e.y / 2u), (int)(e.z / 2u));
            } else {
                const int ss = 8 << (int)((p.tex >> 20) & 7u), ts = 8 << (int)((p.tex >> 23) & 7u);
                const uint tex = texel(p.tex, p.pltt, ss / 2, ts / 2);
                tint = int4(channel5((int)(tex & 31u)), channel5((int)((tex >> 5) & 31u)),
                            channel5((int)((tex >> 10) & 31u)), (int)((tex >> 16) & 31u));
            }
            share *= (float)tint.a / 31.0f;
            shade = floor(((shade + 1.0f) * (float3(tint.rgb) + 1.0f) - 1.0f) / (fine != 0u ? 256.0f : 64.0f));
        }
        if (share <= 0.0f) {
            discard;
        }
#if !defined(NATIVE3D_RASTER_DEPTH)
        o.depth = (float)max((int)depth - 0x200, 0) / 16777216.0f;
#endif
        o.colour = float4(shade / cmax, share);
        return o;
    }
#endif
    // the depth test "equal" passes within 0x200 above: tested as less or equal, 0x200 nearer
#if !defined(NATIVE3D_RASTER_DEPTH)
    o.depth = (float)((p.attr & 0x4000u) != 0u ? max((int)depth - 0x200, 0) : (int)depth) / 16777216.0f;
#endif
    o.depth24 = (float)depth;
    if (mode == 3u && id == 0u) {
        return o; // a shadow mask: only its depth test counts (it writes no target)
    }
    {
        const int4 c = polygon_color(p, alpha, i.shade.xyz, st.x, st.y, footprint, i.art != 0u, i.texels);
#if defined(NATIVE3D_SOLID)
        const bool opaque = true;
#else
        const bool opaque = c.w == 31 && mode != 3u;
#endif
        const float3 rgb = (float3)c.xyz / (fine != 0u ? 255.0f : 63.0f);
        // the DS's blend: (colour (a + 1) + what was there (31 - a)) / 32; an opaque pixel replaces
        const float s = opaque || (disp3dcnt & 8u) == 0u ? 1.0f : (float)(c.w + 1) / 32.0f;
        const uint fog = (p.attr >> 15) & 1u;
#if !defined(NATIVE3D_SOLID)
        if ((disp3dcnt & 4u) != 0u ? c.w <= (int)(alpha_ref & 31u) : c.w == 0) {
            discard; // the alpha test
        }
        if ((pixels == 1u && !opaque) || (pixels == 2u && opaque)) {
            discard; // the other draw's
        }
#endif
        o.colour = float4(rgb * s, s);
        o.first = float4(rgb, 1.0f);
        // an opaque pixel takes its polygon's fog bit, a translucent one only clears it
        o.fog = float4((float)fog, 0.0f, 0.0f, opaque || fog == 0u ? 1.0f : 0.0f);
        o.opaque = float4((float)id / 255.0f, (float)edge, 0.0f, opaque ? 1.0f : 0.0f);
        // (blue: a clip volume's owner's polygon ID and fog bit, plus one, for native3d_clip_end.hlsl; only an
        // owner's pipeline writes the channel)
        o.flags = float4(opaque ? 0.0f : 1.0f, (float)(((uint)p.flags >> 3) & 1u), (float)(1u + id + fog * 64u) / 255.0f,
                         opaque ? 1.0f : (float)c.w / 31.0f);
    }
    return o;
}
