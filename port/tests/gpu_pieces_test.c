/* An animated picture's quads (host/render/gpu_pieces.c) against the same picture worked out texel by texel, as
 * port/shaders/onescreen.hlsl's animated_at does (but ended at the picture's edges: that one ends at its tiles', up
 * to 63 texels past them). Skipped without a graphics card. */
#include "../host/render/gpu_pieces.h"
#include "../ui/composition.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define ATLAS 64
#define MOST_W 400
#define MOST_H 300
#define SKIPPED 77
#define NEAR 3 /* of 255: the card rounds after every piece, and filters in 256ths of a texel */

static SDL_GPUDevice *device;
static uint8_t atlas_rgba[ATLAS * ATLAS * 4];

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static float atlas_at(int x, int y, int c)
{
    return (float)atlas_rgba[(y * ATLAS + x) * 4 + c] / 255.0f;
}

static float filtered(float ix, float iy, const int *lo, const int *hi, int c)
{
    const int x0 = (int)floorf(ix - 0.5f), y0 = (int)floorf(iy - 0.5f);
    const float fx = ix - 0.5f - (float)x0, fy = iy - 0.5f - (float)y0;
    const int ax = SDL_clamp(x0, lo[0], hi[0]), bx = SDL_clamp(x0 + 1, lo[0], hi[0]);
    const int ay = SDL_clamp(y0, lo[1], hi[1]), by = SDL_clamp(y0 + 1, lo[1], hi[1]);
    const float top = atlas_at(ax, ay, c) * (1.0f - fx) + atlas_at(bx, ay, c) * fx;
    const float bottom = atlas_at(ax, by, c) * (1.0f - fx) + atlas_at(bx, by, c) * fx;
    return top * (1.0f - fy) + bottom * fy;
}

static void expected(const KhdaysPiecesDraw *d, int x, int y, float *c)
{
    const KhdaysPiece *pieces = (const KhdaysPiece *)d->pieces;
    const float px = ((float)x + 0.5f - d->at_x) / d->scale, py = ((float)y + 0.5f - d->at_y) / d->scale;
    const uint32_t mode = (d->master >> 14) & 3u;
    const float factor = (float)SDL_min(d->master & 31u, 16u) / 16.0f;
    for (int n = 0; n < 3; ++n) {
        c[n] = (float)((d->ground >> (8 * n)) & 255u) / 255.0f;
    }
    for (int i = 0; i < d->piece_count && px >= 0.0f && py >= 0.0f && px < (float)d->picture_w &&
                    py < (float)d->picture_h; ++i) {
        const KhdaysPiece *p = &pieces[i];
        const float *r = p->rect, *t = p->texels;
        const int lo[2] = {(int)SDL_min(t[0], t[0] + t[2]), (int)SDL_min(t[1], t[1] + t[3])};
        const int hi[2] = {(int)SDL_max(t[0], t[0] + t[2]) - 1, (int)SDL_max(t[1], t[1] + t[3]) - 1};
        float s[4], fx, fy;
        if (px < r[0] || py < r[1] || px >= r[2] || py >= r[3]) {
            continue;
        }
        fx = (px - r[0]) / (r[2] - r[0]);
        fy = (py - r[1]) / (r[3] - r[1]);
        for (int n = 0; n < 4; ++n) {
            const float *k = p->corners;
            const float top = k[n] * (1.0f - fx) + k[4 + n] * fx, bottom = k[8 + n] * (1.0f - fx) + k[12 + n] * fx;
            s[n] = clampf(filtered(t[0] + fx * t[2], t[1] + fy * t[3], lo, hi, n) * (top * (1.0f - fy) + bottom * fy),
                          0.0f, 1.0f);
        }
        for (int n = 0; n < 3; ++n) {
            c[n] = p->blend == KHDAYS_PIECE_ADD    ? clampf(c[n] + s[n] * s[3], 0.0f, 1.0f)
                   : p->blend == KHDAYS_PIECE_TAKE ? clampf(c[n] - s[n] * s[3], 0.0f, 1.0f)
                                                   : c[n] * (1.0f - s[3]) + s[n] * s[3];
        }
    }
    for (int n = 0; n < 3; ++n) {
        c[n] = mode == 1u ? c[n] + (1.0f - c[n]) * factor : mode == 2u ? c[n] * (1.0f - factor) : c[n];
    }
}

static int submit(SDL_GPUCommandBuffer *cmd)
{
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    const int ok = fence != NULL && SDL_WaitForGPUFences(device, true, &fence, 1);
    if (fence != NULL) {
        SDL_ReleaseGPUFence(device, fence);
    }
    return ok;
}

static SDL_GPUTexture *atlas_on_card(void)
{
    SDL_GPUTextureCreateInfo info;
    SDL_GPUTransferBufferCreateInfo room;
    SDL_GPUTransferBuffer *transfer;
    SDL_GPUTextureTransferInfo from;
    SDL_GPUTextureRegion to;
    SDL_GPUTexture *texture;
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass *copy;
    void *mapped;
    SDL_zero(info);
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = info.height = ATLAS;
    info.layer_count_or_depth = info.num_levels = 1;
    texture = SDL_CreateGPUTexture(device, &info);
    SDL_zero(room);
    room.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    room.size = sizeof(atlas_rgba);
    transfer = SDL_CreateGPUTransferBuffer(device, &room);
    mapped = transfer != NULL ? SDL_MapGPUTransferBuffer(device, transfer, false) : NULL;
    if (cmd == NULL || texture == NULL || mapped == NULL) {
        return NULL;
    }
    memcpy(mapped, atlas_rgba, sizeof(atlas_rgba));
    SDL_UnmapGPUTransferBuffer(device, transfer);
    SDL_zero(from);
    from.transfer_buffer = transfer;
    SDL_zero(to);
    to.texture = texture;
    to.w = to.h = ATLAS;
    to.d = 1;
    copy = SDL_BeginGPUCopyPass(cmd);
    SDL_UploadToGPUTexture(copy, &from, &to, false);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return submit(cmd) ? texture : NULL;
}

/* Draws `d`, reads it back and counts the texels further than NEAR from what is expected; -1 on an error. */
static int compare(const char *what, const KhdaysPiecesDraw *d)
{
    static uint8_t got[MOST_W * MOST_H * 4];
    const Uint32 bytes = (Uint32)(d->width * d->height * 4);
    SDL_GPUTransferBufferCreateInfo room;
    SDL_GPUTransferBuffer *transfer;
    SDL_GPUTextureTransferInfo to;
    SDL_GPUTextureRegion from;
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass *copy;
    const void *mapped;
    int w = 0, h = 0, wrong = 0, most = 0;
    if (cmd == NULL || !khdays_gpu_pieces_draw(cmd, d)) {
        fprintf(stderr, "%s: not drawn: %s\n", what, SDL_GetError());
        return -1;
    }
    SDL_zero(room);
    room.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    room.size = bytes;
    transfer = SDL_CreateGPUTransferBuffer(device, &room);
    SDL_zero(to);
    to.transfer_buffer = transfer;
    SDL_zero(from);
    from.texture = khdays_gpu_pieces_texture(d->stored, &w, &h);
    from.w = (Uint32)w;
    from.h = (Uint32)h;
    from.d = 1;
    if (transfer == NULL || w != d->width || h != d->height) {
        fprintf(stderr, "%s: %dx%d instead of %dx%d\n", what, w, h, d->width, d->height);
        return -1;
    }
    copy = SDL_BeginGPUCopyPass(cmd);
    SDL_DownloadFromGPUTexture(copy, &from, &to);
    SDL_EndGPUCopyPass(copy);
    mapped = submit(cmd) ? SDL_MapGPUTransferBuffer(device, transfer, false) : NULL;
    if (mapped == NULL) {
        fprintf(stderr, "%s: not read back: %s\n", what, SDL_GetError());
        return -1;
    }
    memcpy(got, mapped, bytes);
    SDL_UnmapGPUTransferBuffer(device, transfer);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t *g = &got[(y * w + x) * 4];
            float c[3];
            int off = g[3] == 255 ? 0 : 255;
            expected(d, x, y, c);
            for (int n = 0; n < 3; ++n) {
                off = SDL_max(off, SDL_abs((int)g[n] - (int)(c[n] * 255.0f + 0.5f)));
            }
            most = SDL_max(most, off);
            if (off > NEAR && wrong++ == 0) {
                fprintf(stderr, "%s: %d,%d is %d %d %d, expected %.1f %.1f %.1f\n", what, x, y, g[0], g[1], g[2],
                        (double)c[0] * 255.0, (double)c[1] * 255.0, (double)c[2] * 255.0);
            }
        }
    }
    printf("%s: %d texels off, the most %d\n", what, wrong, most);
    return wrong;
}

#define SAME(r, g, b, a) {r, g, b, a, r, g, b, a, r, g, b, a, r, g, b, a}

int main(void)
{
    /* the blends in turn and again, a piece past the picture's edges, turned over, its corners apart, unseen,
     * brighter than its texels, and smaller than the picture's texels are shown */
    static const KhdaysPiece pieces[] = {
        {{-10.3f, -7.2f, 160.4f, 130.6f}, {0, 0, 64, 64}, SAME(1, 1, 1, 1), KHDAYS_PIECE_OVER, {0}},
        {{20.2f, 10.7f, 90.1f, 60.3f}, {8, 8, 24, 16}, {1, 0, 0, 1, 0, 1, 0, 0.5f, 0, 0, 1, 0, 1, 1, 1, 1},
         KHDAYS_PIECE_OVER, {0}},
        {{30.6f, 20.1f, 120.2f, 70.9f}, {40, 8, -20, 20}, SAME(0.8f, 0.7f, 0.6f, 0.5f), KHDAYS_PIECE_ADD, {0}},
        {{10.1f, 40.3f, 70.7f, 85.2f}, {4, 40, 20, -20}, SAME(1, 1, 1, 0.6f), KHDAYS_PIECE_TAKE, {0}},
        {{0.4f, 0.4f, 100.1f, 80.1f}, {0, 0, 64, 64}, SAME(1, 1, 1, 0), KHDAYS_PIECE_OVER, {7u}},
        {{60.3f, 5.8f, 145.9f, 88.4f}, {32, 32, 1, 1}, SAME(2, 2, 2, 0.4f), KHDAYS_PIECE_OVER, {0}},
        {{5.2f, 5.1f, 25.3f, 25.4f}, {0, 0, 64, 64}, SAME(1, 1, 1, 0.9f), KHDAYS_PIECE_ADD, {0}},
    };
    KhdaysPiecesDraw d;
    int wrong = 0;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        printf("skipped: no video (%s)\n", SDL_GetError());
        return SKIPPED;
    }
    device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL,
                                 false, NULL);
    if (device == NULL) {
        printf("skipped: no graphics card (%s)\n", SDL_GetError());
        return SKIPPED;
    }
    for (int i = 0; i < ATLAS * ATLAS; ++i) {
        const int x = i % ATLAS, y = i / ATLAS;
        atlas_rgba[4 * i] = (uint8_t)(x * 4);
        atlas_rgba[4 * i + 1] = (uint8_t)(y * 4);
        atlas_rgba[4 * i + 2] = (uint8_t)((x / 4 + y / 4) % 2 * 200 + 20);
        atlas_rgba[4 * i + 3] = (uint8_t)(255 - (x + y));
    }
    SDL_zero(d);
    d.atlas = atlas_on_card();
    d.atlas_w = d.atlas_h = ATLAS;
    d.pieces = pieces;
    d.piece_count = SDL_arraysize(pieces);
    d.ground = 0x604020u;
    d.picture_w = 150;
    d.picture_h = 90;
    d.scale = 2.0f;
    d.width = 300;
    d.height = 180;
    if (d.atlas == NULL || !khdays_gpu_pieces_open(device)) {
        fprintf(stderr, "not made: %s\n", SDL_GetError());
        return 1;
    }
    wrong |= compare("as large as the target", &d);
    d.height = 200; /* the ground above and below it: nothing of the pieces past its edges there */
    d.at_y = 10.0f;
    d.master = 2u << 14 | 5u;
    wrong |= compare("inside the target, darker", &d);
    d.scale = 1.37f; /* smaller, its sides past the target's */
    d.width = 190;
    d.height = 123;
    d.at_x = -7.75f;
    d.at_y = 0.0f;
    d.master = 1u << 14 | 9u;
    wrong |= compare("covering the target, brighter", &d);
    d.stored = 1; /* the other target, for a compute pass */
    wrong |= compare("stored", &d);
    khdays_gpu_pieces_close();
    SDL_ReleaseGPUTexture(device, d.atlas);
    SDL_DestroyGPUDevice(device);
    SDL_Quit();
    return wrong != 0;
}
