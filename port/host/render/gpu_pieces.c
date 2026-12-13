#include "gpu_pieces.h"

#include "generated/pieces_ps.h"
#include "generated/pieces_vs.h"
#include "../../ui/composition.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* A piece as the card takes it, one an instance: KhdaysPiece, `unused[0]` whether it is plain (pieces.hlsl). */
#define PIECE_BYTES ((Uint32)sizeof(KhdaysPiece))
#define BLENDS 3 /* KHDAYS_PIECE_OVER, KHDAYS_PIECE_ADD, KHDAYS_PIECE_TAKE */
#define FIRST_ROOM 96u

typedef struct Place {
    float scale[2], at[2], atlas[2], unused[2];
} Place;

static SDL_GPUDevice *device;
static SDL_GPUGraphicsPipeline *pipeline[BLENDS];
static SDL_GPUSampler *filtered;
static SDL_GPUBuffer *instances;
static SDL_GPUTransferBuffer *upload;
static uint32_t room; /* the pieces both buffers hold */
static struct {
    SDL_GPUTexture *texture;
    int w, h;
} targets[2]; /* KhdaysPiecesDraw.stored's */
static int ready;

static SDL_GPUShader *make_shader(const unsigned char *dxil, unsigned dxil_size, const unsigned char *spirv,
                                  unsigned spirv_size, const unsigned char *msl, unsigned msl_size, const char *entry,
                                  SDL_GPUShaderStage stage)
{
    SDL_GPUShaderCreateInfo info;
    const SDL_GPUShaderFormat have = SDL_GetGPUShaderFormats(device);
    SDL_zero(info);
    if (have & SDL_GPU_SHADERFORMAT_DXIL) {
        info.code = dxil;
        info.code_size = dxil_size;
        info.format = SDL_GPU_SHADERFORMAT_DXIL;
    } else if (have & SDL_GPU_SHADERFORMAT_SPIRV) {
        info.code = spirv;
        info.code_size = spirv_size;
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    } else if (have & SDL_GPU_SHADERFORMAT_MSL) {
        info.code = msl;
        info.code_size = msl_size - 1; /* the text without its final zero */
        info.format = SDL_GPU_SHADERFORMAT_MSL;
    } else {
        SDL_SetError("the device takes none of the shader formats this build carries");
        return NULL;
    }
    info.entrypoint = entry;
    info.stage = stage;
    info.num_samplers = stage == SDL_GPU_SHADERSTAGE_FRAGMENT ? 1 : 0;
    info.num_uniform_buffers = stage == SDL_GPU_SHADERSTAGE_VERTEX ? 1 : 0;
    return SDL_CreateGPUShader(device, &info);
}

static SDL_GPUGraphicsPipeline *make_pipeline(SDL_GPUShader *vs, SDL_GPUShader *ps, uint32_t blend)
{
    static const Uint32 colours = (Uint32)offsetof(KhdaysPiece, corners);
    SDL_GPUGraphicsPipelineCreateInfo info;
    SDL_GPUVertexBufferDescription buffer;
    SDL_GPUVertexAttribute attribute[7];
    SDL_GPUColorTargetDescription colour;
    SDL_zero(info);
    SDL_zero(buffer);
    SDL_zeroa(attribute);
    SDL_zero(colour);
    buffer.pitch = PIECE_BYTES;
    buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
    for (Uint32 i = 0; i < SDL_arraysize(attribute); ++i) {
        attribute[i].location = i;
        attribute[i].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
        attribute[i].offset = i < 2 ? i * 16u : colours + (i - 2u) * 16u; /* the rectangle, the texels, the corners */
    }
    attribute[6].format = SDL_GPU_VERTEXELEMENTFORMAT_UINT;
    attribute[6].offset = (Uint32)offsetof(KhdaysPiece, unused);
    info.vertex_input_state.vertex_buffer_descriptions = &buffer;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = attribute;
    info.vertex_input_state.num_vertex_attributes = SDL_arraysize(attribute);
    info.vertex_shader = vs;
    info.fragment_shader = ps;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.enable_depth_clip = true; /* (the device has no depth clamping: gpu_native3d.c) */
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    /* over: its colour by its alpha over what is there; add and take: added to it, taken from it. The target's
     * own alpha stays 1. */
    colour.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    colour.blend_state.enable_blend = true;
    colour.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    colour.blend_state.dst_color_blendfactor =
        blend == KHDAYS_PIECE_OVER ? SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE;
    colour.blend_state.color_blend_op =
        blend == KHDAYS_PIECE_TAKE ? SDL_GPU_BLENDOP_REVERSE_SUBTRACT : SDL_GPU_BLENDOP_ADD;
    colour.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    colour.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colour.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    info.target_info.color_target_descriptions = &colour;
    info.target_info.num_color_targets = 1;
    return SDL_CreateGPUGraphicsPipeline(device, &info);
}

/* Room for `count` pieces; what was there is not kept. */
static int ensure_room(uint32_t count)
{
    SDL_GPUBufferCreateInfo buffer;
    SDL_GPUTransferBufferCreateInfo transfer;
    uint32_t want = room != 0 ? room : FIRST_ROOM;
    if (count <= room) {
        return 1;
    }
    while (want < count) {
        want *= 2;
    }
    if (instances != NULL) {
        SDL_ReleaseGPUBuffer(device, instances);
    }
    if (upload != NULL) {
        SDL_ReleaseGPUTransferBuffer(device, upload);
    }
    SDL_zero(buffer);
    buffer.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    buffer.size = want * PIECE_BYTES;
    instances = SDL_CreateGPUBuffer(device, &buffer);
    SDL_zero(transfer);
    transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer.size = want * PIECE_BYTES;
    upload = SDL_CreateGPUTransferBuffer(device, &transfer);
    room = instances != NULL && upload != NULL ? want : 0;
    return room != 0;
}

static int ensure_target(int stored, int width, int height)
{
    SDL_GPUTextureCreateInfo info;
    SDL_GPUTexture *target = targets[stored].texture;
    if (target != NULL && targets[stored].w == width && targets[stored].h == height) {
        return 1;
    }
    if (target != NULL) {
        SDL_ReleaseGPUTexture(device, target);
    }
    SDL_zero(info);
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
                 (stored ? SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE : SDL_GPU_TEXTUREUSAGE_SAMPLER);
    info.width = (Uint32)width;
    info.height = (Uint32)height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    target = width > 0 && height > 0 ? SDL_CreateGPUTexture(device, &info) : NULL;
    targets[stored].texture = target;
    targets[stored].w = target != NULL ? width : 0;
    targets[stored].h = target != NULL ? height : 0;
    return target != NULL;
}

int khdays_gpu_pieces_open(SDL_GPUDevice *d)
{
    SDL_GPUSamplerCreateInfo info;
    SDL_GPUShader *vs, *ps;
    device = d;
    vs = make_shader(pieces_vs_dxil, pieces_vs_dxil_size, pieces_vs_spirv, pieces_vs_spirv_size, pieces_vs_msl,
                     pieces_vs_msl_size, PIECES_VS_ENTRY, SDL_GPU_SHADERSTAGE_VERTEX);
    ps = make_shader(pieces_ps_dxil, pieces_ps_dxil_size, pieces_ps_spirv, pieces_ps_spirv_size, pieces_ps_msl,
                     pieces_ps_msl_size, PIECES_PS_ENTRY, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_zero(info);
    info.min_filter = SDL_GPU_FILTER_LINEAR;
    info.mag_filter = SDL_GPU_FILTER_LINEAR;
    info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    filtered = SDL_CreateGPUSampler(device, &info);
    ready = vs != NULL && ps != NULL && filtered != NULL;
    for (uint32_t b = 0; ready && b < BLENDS; ++b) {
        pipeline[b] = make_pipeline(vs, ps, b);
        ready = pipeline[b] != NULL;
    }
    if (!ready) {
        fprintf(stderr, "host: the animated pictures' quads: refused (%s); worked out texel by texel\n",
                SDL_GetError());
    }
    if (vs != NULL) {
        SDL_ReleaseGPUShader(device, vs);
    }
    if (ps != NULL) {
        SDL_ReleaseGPUShader(device, ps);
    }
    return ready;
}

void khdays_gpu_pieces_close(void)
{
    if (device == NULL) {
        return;
    }
    for (int b = 0; b < BLENDS; ++b) {
        if (pipeline[b] != NULL) {
            SDL_ReleaseGPUGraphicsPipeline(device, pipeline[b]);
        }
        pipeline[b] = NULL;
    }
    if (filtered != NULL) {
        SDL_ReleaseGPUSampler(device, filtered);
    }
    if (instances != NULL) {
        SDL_ReleaseGPUBuffer(device, instances);
    }
    if (upload != NULL) {
        SDL_ReleaseGPUTransferBuffer(device, upload);
    }
    for (int t = 0; t < 2; ++t) {
        if (targets[t].texture != NULL) {
            SDL_ReleaseGPUTexture(device, targets[t].texture);
        }
    }
    SDL_zeroa(targets);
    filtered = NULL;
    instances = NULL;
    upload = NULL;
    ready = 0;
    room = 0;
    device = NULL;
}

int khdays_gpu_pieces_ready(void)
{
    return ready;
}

/* Whether anything of it shows: a piece whose corners' alphas are all 0 (one of another part of the menu, or not
 * come yet) changes nothing, however it blends. */
static int shows(const KhdaysPiece *piece)
{
    return piece->blend < BLENDS && (piece->corners[3] > 0.0f || piece->corners[7] > 0.0f ||
                                     piece->corners[11] > 0.0f || piece->corners[15] > 0.0f);
}

/* The screen's master brightness as a piece over everything: white or black, as strong as the DS's factor of
 * 16ths (gfx/onescreen.h ko_bright). 0 when it changes nothing. */
static int brightness_piece(const KhdaysPiecesDraw *d, KhdaysPiece *piece)
{
    const uint32_t mode = (d->master >> 14) & 3u, factor = SDL_min(d->master & 31u, 16u);
    if ((mode != 1u && mode != 2u) || factor == 0u) {
        return 0;
    }
    SDL_zerop(piece);
    piece->rect[0] = -d->at_x / d->scale;
    piece->rect[1] = -d->at_y / d->scale;
    piece->rect[2] = ((float)d->width - d->at_x) / d->scale;
    piece->rect[3] = ((float)d->height - d->at_y) / d->scale;
    for (int c = 0; c < 4; ++c) {
        piece->corners[4 * c] = piece->corners[4 * c + 1] = piece->corners[4 * c + 2] = mode == 1u ? 1.0f : 0.0f;
        piece->corners[4 * c + 3] = (float)factor / 16.0f;
    }
    piece->blend = KHDAYS_PIECE_OVER;
    piece->unused[0] = 1u;
    return 1;
}

/* The target's texels whose middles are in the picture; 0 when there are none. */
static int picture_in_target(const KhdaysPiecesDraw *d, SDL_Rect *r)
{
    const int x0 = SDL_max((int)SDL_ceilf(d->at_x - 0.5f), 0), y0 = SDL_max((int)SDL_ceilf(d->at_y - 0.5f), 0);
    const int x1 = SDL_min((int)SDL_ceilf(d->at_x + (float)d->picture_w * d->scale - 0.5f), d->width);
    const int y1 = SDL_min((int)SDL_ceilf(d->at_y + (float)d->picture_h * d->scale - 0.5f), d->height);
    r->x = x0;
    r->y = y0;
    r->w = x1 - x0;
    r->h = y1 - y0;
    return x1 > x0 && y1 > y0;
}

static void draw_run(SDL_GPURenderPass *pass, const KhdaysPiecesDraw *d, uint32_t blend, uint32_t first, uint32_t count)
{
    /* (binding a pipeline keeps the rest, but each is bound with what it reads: as SDL's own examples do) */
    const SDL_GPUBufferBinding vertices = {instances, 0};
    const SDL_GPUTextureSamplerBinding atlas = {d->atlas, filtered};
    if (count == 0u) {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, pipeline[blend]);
    SDL_BindGPUVertexBuffers(pass, 0, &vertices, 1);
    SDL_BindGPUFragmentSamplers(pass, 0, &atlas, 1);
    SDL_DrawGPUPrimitives(pass, 4, count, 0, first);
}

int khdays_gpu_pieces_draw(SDL_GPUCommandBuffer *cmd, const KhdaysPiecesDraw *d)
{
    const KhdaysPiece *pieces = (const KhdaysPiece *)d->pieces;
    KhdaysPiece brightness;
    const int bright = brightness_piece(d, &brightness), stored = d->stored != 0;
    KhdaysPiece *mapped;
    uint32_t count = 0, first = 0, n = 0;
    SDL_GPUColorTargetInfo colour;
    SDL_GPURenderPass *pass;
    SDL_Rect inside;
    if (!ready || !ensure_room((uint32_t)d->piece_count + 1u) || !ensure_target(stored, d->width, d->height)) {
        ready = 0;
        return 0;
    }
    mapped = (KhdaysPiece *)SDL_MapGPUTransferBuffer(device, upload, true);
    if (mapped == NULL) {
        ready = 0;
        return 0;
    }
    for (int i = 0; i < d->piece_count; ++i) {
        if (shows(&pieces[i])) {
            mapped[count] = pieces[i];
            mapped[count++].unused[0] = 0u;
        }
    }
    if (bright) {
        mapped[count] = brightness;
    }
    SDL_UnmapGPUTransferBuffer(device, upload);
    if (count + (uint32_t)bright != 0u) {
        const SDL_GPUTransferBufferLocation from = {upload, 0};
        const SDL_GPUBufferRegion to = {instances, 0, (count + (uint32_t)bright) * PIECE_BYTES};
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
        SDL_UploadToGPUBuffer(copy, &from, &to, true);
        SDL_EndGPUCopyPass(copy);
    }
    SDL_zero(colour);
    colour.texture = targets[stored].texture;
    colour.clear_color.r = (float)(d->ground & 255u) / 255.0f;
    colour.clear_color.g = (float)((d->ground >> 8) & 255u) / 255.0f;
    colour.clear_color.b = (float)((d->ground >> 16) & 255u) / 255.0f;
    colour.clear_color.a = 1.0f;
    colour.load_op = SDL_GPU_LOADOP_CLEAR;
    colour.store_op = SDL_GPU_STOREOP_STORE;
    colour.cycle = true;
    {
        Place place;
        SDL_zero(place);
        place.scale[0] = 2.0f * d->scale / (float)d->width;
        place.scale[1] = -2.0f * d->scale / (float)d->height;
        place.at[0] = 2.0f * d->at_x / (float)d->width - 1.0f;
        place.at[1] = 1.0f - 2.0f * d->at_y / (float)d->height;
        place.atlas[0] = (float)d->atlas_w;
        place.atlas[1] = (float)d->atlas_h;
        SDL_PushGPUVertexUniformData(cmd, 0, &place, sizeof(place));
    }
    pass = SDL_BeginGPURenderPass(cmd, &colour, 1, NULL);
    if (pass == NULL) {
        ready = 0;
        return 0;
    }
    if (picture_in_target(d, &inside)) {
        uint32_t blend = KHDAYS_PIECE_OVER;
        SDL_SetGPUScissor(pass, &inside);
        for (int i = 0; i < d->piece_count; ++i) {
            if (!shows(&pieces[i])) {
                continue;
            }
            if (pieces[i].blend != blend) {
                draw_run(pass, d, blend, first, n - first);
                first = n;
                blend = pieces[i].blend;
            }
            ++n;
        }
        draw_run(pass, d, blend, first, n - first);
    }
    if (bright) {
        const SDL_Rect whole = {0, 0, d->width, d->height};
        SDL_SetGPUScissor(pass, &whole);
        draw_run(pass, d, KHDAYS_PIECE_OVER, count, 1u);
    }
    SDL_EndGPURenderPass(pass);
    return 1;
}

SDL_GPUTexture *khdays_gpu_pieces_texture(int stored, int *width, int *height)
{
    *width = targets[stored != 0].w;
    *height = targets[stored != 0].h;
    return targets[stored != 0].texture;
}
