// An animated picture (the HD title: ui/composition.h KhdaysPiece) drawn by the card's rasterizer: each piece a
// quad from the atlas, in their order, blended as it says. The picture onescreen.hlsl's animated_at works out
// texel by texel; host/render/gpu_pieces.c says when each is used.

cbuffer Place : register(b0, space1)
{
    float2 place_scale; // the picture's texels to the clip space
    float2 place_at;
    float2 atlas_size;
    float2 unused;
};

struct Piece {
    [[vk::location(0)]] float4 rect : TEXCOORD0;   // its rectangle in the picture's texels: x0, y0, x1, y1
    [[vk::location(1)]] float4 texels : TEXCOORD1; // in the atlas: x, y, w, h (negative: turned over)
    [[vk::location(2)]] float4 left_top : TEXCOORD2;
    [[vk::location(3)]] float4 right_top : TEXCOORD3;
    [[vk::location(4)]] float4 left_bottom : TEXCOORD4;
    [[vk::location(5)]] float4 right_bottom : TEXCOORD5;
    [[vk::location(6)]] uint plain : TEXCOORD6; // 1: its corners' colours alone, nothing of the atlas
};

struct Corner {
    float4 at : SV_Position;
    float2 texel : TEXCOORD0;  // 0-1 of the atlas
    float2 inside : TEXCOORD1; // 0-1 of the piece
    nointerpolation float4 bounds : TEXCOORD2; // the middles of the piece's first and last texels
    nointerpolation float4 left_top : TEXCOORD3;
    nointerpolation float4 right_top : TEXCOORD4;
    nointerpolation float4 left_bottom : TEXCOORD5;
    nointerpolation float4 right_bottom : TEXCOORD6;
    nointerpolation uint plain : TEXCOORD7;
};

#ifdef STAGE_VS
Corner vs_main(Piece piece, uint id : SV_VertexID)
{
    Corner c;
    const float2 inside = float2((float)(id & 1u), (float)(id >> 1));
    const float2 end = max(piece.rect.zw, piece.rect.xy); // (its sides the wrong way round: nothing of it)
    const float2 at = lerp(piece.rect.xy, end, inside);
    const float2 from = piece.texels.xy, to = piece.texels.xy + piece.texels.zw;
    c.at = float4(at * place_scale + place_at, 0.0f, 1.0f);
    c.texel = lerp(from, to, inside) / atlas_size;
    c.inside = inside;
    c.bounds = float4(trunc(min(from, to)) + 0.5f, trunc(max(from, to)) - 0.5f) / atlas_size.xyxy;
    c.left_top = piece.left_top;
    c.right_top = piece.right_top;
    c.left_bottom = piece.left_bottom;
    c.right_bottom = piece.right_bottom;
    c.plain = piece.plain;
    return c;
}
#endif

#ifdef STAGE_PS
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] Texture2D<float4> atlas : register(t0, space2);
[[vk::combinedImageSampler]] [[vk::binding(0, 2)]] SamplerState filtered : register(s0, space2);

float4 ps_main(Corner c) : SV_Target0
{
    const float4 colour = lerp(lerp(c.left_top, c.right_top, c.inside.x), lerp(c.left_bottom, c.right_bottom, c.inside.x),
                               c.inside.y);
    if (c.plain != 0u) {
        return saturate(colour);
    }
    return saturate(atlas.SampleLevel(filtered, clamp(c.texel, c.bounds.xy, c.bounds.zw), 0.0f) * colour);
}
#endif
