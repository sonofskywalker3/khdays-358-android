/* The port's own 2D, composed on the graphics card (gfx_render.h). Each frame uploads both screens'
 * descriptions and palettes, the 3D at 1x and the 2D memory pages that changed; compose2d.hlsl makes
 * each screen at N x, wrapped as a texture of the window's renderer; on one screen onescreen.hlsl
 * then makes the single picture from both. */
#include "gfx_render.h"
#include "cpu_2d.h"
#include "gpu_hd.h"
#include "kh2_sequence_gpu.h"
#include "gpu_raster3d.h"
#include "two_screens.h"
#include "../../runtime/display/frame_package.h"
#include "../../runtime/mods/textures.h"
#include "generated/capture_cs.h"
#include "gpu_pieces.h"
#include "generated/compose2d_cs.h"
#include "generated/compose2d_sparse_cs.h"
#if defined(__ANDROID__)
#include "generated/compose2d_plain_cs.h"
#include "generated/compose2d_split_cs.h"
#include "generated/compose2d_wide_cs.h"
#include "generated/compose2d_sparse_plain_cs.h"
#include "generated/compose2d_sparse_split_cs.h"
#include "generated/compose2d_sparse_wide_cs.h"
#endif
#include "generated/layers2d_cs.h"
#include "generated/final2d_cs.h"
#include "generated/only3d_behind_cs.h"
#include "generated/only3d_cs.h"
#include "generated/over2d_cs.h"
#include "generated/onescreen_cs.h"
#include "generated/onescreen_plain_cs.h"
#include "generated/records2d_cs.h"
#include "generated/shrink_cs.h"
#include "generated/spread2d_cs.h"
#include "../../gfx/spread2d.h"
#include "../../gfx/onescreen.h"
#define KD_FN static inline
typedef uint32_t uint;
#include "../../gfx/only3d.h"
#include "../screens/game_pause.h"

#include <stdio.h>
#include <string.h>

#define PAGE KHDAYS_FRAME_VRAM_PAGE

/* compose2d.hlsl's parameters, as this file fills them in; compose_params gives them to the shader packed into
 * its constant buffer's 32 words (the shader says why no more). */
typedef struct Compose2dParams {
    uint32_t scale, width, height, source3d, disp3dcnt, swap_params, clear_color, clear_depth;
    uint32_t fog_color, fog_offset, fine, offset3d;
    uint32_t edge_colors[4];
    uint32_t fog_table[8];
    uint32_t scale3d, width3d, height3d, smooth3d;  /* the 3D's own scale (the 2D finer than it) */
    uint32_t hud3d, hud_width, hud_height; /* the HUD's 3D apart (gpu_raster3d.h), at `scale` */
    uint32_t row0, layers_off;   /* rows past the DS's (lower_layout.h), layers left out */
    uint32_t layers1x_rows; /* layers2d.hlsl's rows from row0, or 0 */
    uint32_t pre_mode; /* compose2d.hlsl: 0 each pixel composed, 1 the DS-sized pass, 2 its verdicts read (pre2d),
                        * 3 a thread a DS pixel (coarse_2d) */
    uint32_t list;     /* with pre_mode 2: only the dots spread2d.hlsl listed (sparse) */
    uint32_t origin_x, origin_y; /* the DS pixel the dispatch starts at, multiples of 8 (one_reads' tiles) */
} Compose2dParams;

/* compose2d.hlsl's constant buffer, register for register. */
typedef struct Compose2dBlock {
    uint32_t scale, width, height, modes, disp3dcnt, swap_params, clear_color, clear_depth;
    uint32_t fog_color, fog_offset, fine, offset3d;
    uint32_t edge_colors[4];
    uint32_t fog_table[8];
    uint32_t scale3d, width3d, height3d, hud_width;
    uint32_t hud_height, row0, layers_off, layers1x_rows;
} Compose2dBlock;
SDL_COMPILE_TIME_ASSERT(compose2d_block_words, sizeof(Compose2dBlock) == 32 * sizeof(uint32_t));

/* The next compose2d pass's parameters. */
static void compose_params(SDL_GPUCommandBuffer *cmd, const Compose2dParams *p)
{
    Compose2dBlock b;
    b.scale = p->scale;
    b.width = p->width;
    b.height = p->height;
    /* compose2d.hlsl `modes`: source3d in bits 0-1, smooth3d in 2, hud3d in 3, pre_mode in 4-5, list in 6, and the
     * origin in eighths (one_reads' tiles): x in bits 8-19, y in 20-31. In this word, the block's 32 words all taken */
    b.modes = (p->source3d & 3u) | (p->smooth3d != 0u ? 4u : 0u) | (p->hud3d != 0u ? 8u : 0u) | (p->pre_mode & 3u) << 4 |
              (p->list != 0u ? 0x40u : 0u) | ((p->origin_x / 8u) & 0xfffu) << 8 | ((p->origin_y / 8u) & 0xfffu) << 20;
    b.disp3dcnt = p->disp3dcnt;
    b.swap_params = p->swap_params;
    b.clear_color = p->clear_color;
    b.clear_depth = p->clear_depth;
    b.fog_color = p->fog_color;
    b.fog_offset = p->fog_offset;
    b.fine = p->fine;
    b.offset3d = p->offset3d;
    memcpy(b.edge_colors, p->edge_colors, sizeof(b.edge_colors));
    memcpy(b.fog_table, p->fog_table, sizeof(b.fog_table));
    b.scale3d = p->scale3d;
    b.width3d = p->width3d;
    b.height3d = p->height3d;
    b.hud_width = p->hud_width;
    b.hud_height = p->hud_height;
    b.row0 = p->row0;
    b.layers_off = p->layers_off;
    b.layers1x_rows = p->layers1x_rows;
    SDL_PushGPUComputeUniformData(cmd, 0, &b, sizeof(b));
}

/* spread2d.hlsl's constant buffer, register for register. */
typedef struct Spread2dParams {
    uint32_t dots_w, dots_h, flags, origin_x, origin_y, hofs3d, backdrop8, pad0;
    uint32_t desc_flags, desc_blend, desc_coef, desc_master, desc_wide, pad1, pad2, pad3; /* PRE_OVER3D's */
} Spread2dParams; /* (its pass also takes compose2d.hlsl's block, as the screen's composition does) */

/* layers2d.hlsl's constant buffer, register for register. */
typedef struct Layers2dParams {
    uint32_t rows, row0, layers_off, pad;
} Layers2dParams;

/* onescreen.hlsl's constant buffer, register for register. */
typedef struct OneScreenParams {
    uint32_t scale, width, height, has3d, disp3dcnt, swap_params, clear_color, clear_depth;
    uint32_t fog_color, fog_offset, fine, shape_count;
    uint32_t edge_colors[4];
    uint32_t fog_table[8];
    uint32_t frame, rule, masters, backdrop;
    uint32_t a_upper, backdrop_w, backdrop_h, hide3d;
    float backdrop_scale, backdrop_x, backdrop_y; /* picture texels per its texel, its top-left */
    uint32_t piece_count;                         /* an animated picture's pieces this frame */
    uint32_t animated;                            /* 1: an animated picture (`backdrop` its ground) */
    uint32_t bin_tile, bin_tiles_x, bin_tiles_y;  /* its pieces' tiles (bin_pieces), after the pieces */
    uint32_t scale3d, width3d, height3d, smooth3d; /* the 3D's own scale (the picture finer than it) */
    uint32_t hud3d;                                /* the HUD's 3D apart (gpu_raster3d.h), at `scale` */
    uint32_t origin_x, origin_y;                   /* the texel a dispatch starts at (one_covers) */
    uint32_t source_scales;                        /* upper2d's scale in bits 0-15, lower2d's in 16-31 */
    uint32_t reach_low, reach_high;                /* the shapes reaching the part drawn, a bit each */
} OneScreenParams;

/* The areas of the package's 2D memory, each in a buffer of its own. */
enum { ABG, AOBJ, BBG, BOBJ, ABGEXT, AOBJEXT, BBGEXT, BOBJEXT, VRAM, AREAS };
static const struct {
    int first, pages;
} area[AREAS] = {
    {KHDAYS_2D_ABG, 32},    {KHDAYS_2D_AOBJ, 16},  {KHDAYS_2D_BBG, 8},     {KHDAYS_2D_BOBJ, 8}, {KHDAYS_2D_ABGEXT, 2},
    {KHDAYS_2D_AOBJEXT, 1}, {KHDAYS_2D_BBGEXT, 2}, {KHDAYS_2D_BOBJEXT, 1}, {KHDAYS_2D_VRAM, 8},
};

static SDL_GPUDevice *device;
static SDL_GPUComputePipeline *compose;
/* Instead of it where its driver can't compile all of it (make_compose_parts): one for each kind of frame. */
static SDL_GPUComputePipeline *compose_wide, *compose_plain, *compose_split;
/* compose2d_sparse.hlsl, as compose and its parts: made when the 2D is first composed once a DS pixel (sparse_for) */
static SDL_GPUComputePipeline *sparse_whole, *sparse_wide, *sparse_plain, *sparse_split;
static int sparse_made; /* 0 not tried, 1 made, -1 refused */
static SDL_GPUComputePipeline *compose_engine[2]; /* this frame's, by what the engine's description ended up as */
/* Eight buffers per pass, the most SDL's GPU API binds. The layers' and sprites' memory buffers also
 * hold the map of their replaced (HD) tiles; each description buffer also holds its palettes. */
static SDL_GPUBuffer *memory[AREAS], *desc[2], *layer3d;
static uint32_t hd2d_version[KHDAYS_FRAME_HD2D_PAGES]; /* the change counts of the card's copy */
#define HD2D_PAGE (KHDAYS_FRAME_HD2D_PAGE_WORDS * 4u)
#define DESC_BYTES (KHDAYS_DESC_WORDS * 4u + 0x400u) /* the description, then the palettes */
/* ... then the screen's elements (gfx/elements.h); each buffer grows to the most any frame needed */
static uint32_t desc_bytes[2];

/* KHDAYS_GPU_SKIP=a,b: passes not dispatched, to measure what each costs (the picture is then wrong) */
/* KHDAYS_GPU_TIME: each submission waited for, after the card is idle, and its time said every 120, or every n
 * with a value of 2 or more (KHDAYS_GPU_TIME=10: a card that makes a picture a second) */
#define GPU_TIME_LABELS 32
static int gpu_submit_timed(SDL_GPUDevice *dev, SDL_GPUCommandBuffer *cmd, const char *label)
{
    /* (8 were too few: a picture has a dozen passes or more, and every label past the eighth was counted as one) */
    static const char *labels[GPU_TIME_LABELS];
    static double total_ms[GPU_TIME_LABELS], before_ms[GPU_TIME_LABELS];
    static int count[GPU_TIME_LABELS];
    SDL_GPUFence *fence;
    Uint64 t0;
    int k = 0;
    const char *asked = SDL_getenv("KHDAYS_GPU_TIME");
    const int every = asked != NULL && SDL_atoi(asked) > 1 ? SDL_atoi(asked) : 120;
    if (asked == NULL) {
        return SDL_SubmitGPUCommandBuffer(cmd);
    }
    while (k < GPU_TIME_LABELS - 1 && labels[k] != NULL && SDL_strcmp(labels[k], label) != 0) {
        ++k;
    }
    labels[k] = label;
    t0 = SDL_GetTicksNS();
    SDL_WaitForGPUIdle(dev); /* what came before not counted, but said: work without a name of its own */
    before_ms[k] += (double)(SDL_GetTicksNS() - t0) / 1e6;
    t0 = SDL_GetTicksNS();
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (fence == NULL) {
        return 0;
    }
    SDL_WaitForGPUFences(dev, true, &fence, 1);
    SDL_ReleaseGPUFence(dev, fence);
    total_ms[k] += (double)(SDL_GetTicksNS() - t0) / 1e6;
    if (++count[k] >= every) {
        fprintf(stderr, "gpu time: %s %.2f ms on average, after %.2f ms of what was sent before\n", label,
                total_ms[k] / count[k], before_ms[k] / count[k]);
        total_ms[k] = before_ms[k] = 0.0;
        count[k] = 0;
    }
    return 1;
}

/* KHDAYS_GPU_TIME: the work so far submitted and timed as `label`, a new command buffer for the rest */
static void gpu_split(SDL_GPUDevice *dev, SDL_GPUCommandBuffer **cmd, const char *label)
{
    if (SDL_getenv("KHDAYS_GPU_TIME") != NULL) {
        gpu_submit_timed(dev, *cmd, label);
        *cmd = SDL_AcquireGPUCommandBuffer(dev);
    }
}

static int gpu_skip(const char *pass)
{
    const char *list = SDL_getenv("KHDAYS_GPU_SKIP");
    return list != NULL && SDL_strstr(list, pass) != NULL;
}

#define SPRITE_ROW_BYTES (256u * 4u * 4u) /* each row's sprites: a bit each, 128 */

static uint32_t element_bytes(const KhdaysFramePackage *p, int e)
{
    /* ... and the parts left out (KD_LEFT_OUT), and each row's sprites (sprite_rows) */
    const uint32_t left = p->desc2d[e][KD_LEFT_OUT] != 0 ? (KE_LEFT_CELL_WORDS + KE_LEFT_OBJ_WORDS) * 4u : 0u;
    return p->elements[e].count * KE_WORDS * 4u + left + SPRITE_ROW_BYTES;
}

/* The sprites each row (modulo 256) shows, for compose.h kd_sprites to look at only those: a sprite in
 * the rows of its box, as kd_sprites measures them. */
static int every_sprite = -1; /* KHDAYS_SPRITE_ROWS=all: every sprite on every row, as before the lists */

void khdays_gfx_render_every_sprite(int every)
{
    every_sprite = every;
}

static void sprite_rows(const uint32_t *description, uint32_t *rows)
{
    if (every_sprite < 0) {
        every_sprite =
            SDL_getenv("KHDAYS_SPRITE_ROWS") != NULL && SDL_strcmp(SDL_getenv("KHDAYS_SPRITE_ROWS"), "all") == 0;
    }
    memset(rows, every_sprite ? 0xff : 0, SPRITE_ROW_BYTES);
    if (every_sprite) {
        return;
    }
    for (uint32_t i = 0; i < 128u; ++i) {
        const uint32_t base = KD_SPRITES + i * KD_SPRITE_WORDS;
        const uint32_t box = description[base + KDS_BOX], y = box & 0xffu, height = (box >> 16) & 0xffu;
        if (!(description[base + KDS_SIZE] & KDS_SHOWN)) {
            continue;
        }
        for (uint32_t dy = 0; dy < height; ++dy) {
            rows[((y + dy) & 255u) * 4u + i / 32u] |= 1u << (i % 32u);
        }
    }
}

/* The size of area `a`'s buffer: its pages and, for the layers' and the
 * sprites' memory, a 2 KB map page for each page. */
static Uint32 area_bytes(int a)
{
    return (Uint32)area[a].pages * (PAGE + (a <= BOBJ ? HD2D_PAGE : 0u));
}
static SDL_GPUTexture *dummy3d[2];   /* bound in place of the 3D targets at 1x */
static SDL_GPUTexture *dummy_hud[2]; /* and of the HUD's apart when there is none */
static SDL_GPUTexture *screen[2];
/* layers2d.hlsl: each engine's layers at each DS pixel, looked up once, before compose2d.hlsl's pass */
static SDL_GPUComputePipeline *layers_pipeline;
static SDL_GPUTexture *layers1x[2];
/* compose2d.hlsl's DS-sized pass: per DS pixel (PRE_COLUMNS of them a row) whether its output pixels can skip the
 * composition, and its colour when they all have it */
static SDL_GPUTexture *pre2d[2];
#define PRE_COLUMNS (4 * KHDAYS_FRAME_W)
#define PRE_SCALE_MIN 3 /* below it the DS-sized pass costs more than it spares (2x on the TCL: 30 fps with, 33 without) */
SDL_COMPILE_TIME_ASSERT(spread_list_w, 2 * PRE_COLUMNS == SPREAD_LIST_W && SPREAD_LIST_ROW == 4 * KHDAYS_FRAME_H &&
                                           SPREAD_LIST_W * SPREAD_LIST_ROWS >= PRE_COLUMNS * KHDAYS_FRAME_H + 1 &&
                                           SPREAD_FLAG_WORDS * 32 == PRE_COLUMNS * KHDAYS_FRAME_H &&
                                           SPREAD_FLAG_ROWS * SPREAD_LIST_W >= SPREAD_FLAG_WORDS);
/* The 2D composed once a DS dot (gfx/spread2d.h, KHDAYS_2D_SPARSE=0 turns it off): after the DS-sized pass,
 * spread2d.hlsl writes the output texels of the dots alike at every place in them and lists the others; compose2d
 * composes only the listed dots' texels, as many groups as `spread_groups` (an indirect dispatch's) says. */
static SDL_GPUComputePipeline *spread_pipeline;
static SDL_GPUBuffer *spread_groups[2];
static int sparse_2d = -1;
/* Whether the frame's work so far is handed to the card before the list's dispatch. On an Intel card through
 * Direct3D 12 (UHD 770, driver 31.0.101.4255) the indirect dispatch ran with too few groups when the passes that
 * wrote its buffer were in the same command buffer: the list's last dots -- or all of them -- kept an older
 * picture's texels (a menu's text in grey blocks, changing from picture to picture), though the buffer read back
 * afterwards held the right count. Handed over first, the picture is right; the same card through Vulkan and
 * other cards are right without it. KHDAYS_LIST_FLUSH=0 or 1 says otherwise, to try a card. */
static int list_flush;
/* Whether the card has finished all it was given before each engine's 2D layers pass is handed to it (with the
 * frame's 2D uploads before the first). On a Mali-G57 (TCL NXTPAPER 11 Plus, Vulkan, driver 32.1.0) with Fast 2D
 * on, the device was lost (VK_ERROR_DEVICE_LOST) about one run in four at the first picture of a scene (the scene
 * after DAY 7 of a new game), though SDL's barriers are meant to order the work; with the card idle there first,
 * 1 in 32 (2026-11-26). Handing the work over there without the wait was not enough (5 lost in 16). A
 * workaround, not a cure: the driver's fault itself is not known. With Fast 2D on it costs that card about 3.5
 * pictures a second of 55 in that scene; with it off, nothing that could be measured (49-51). A Mali-G57 only,
 * as Fast 2D's automatic setting (gpu_present.c): the Air Mini's Mali-G76 lost the device in none of 8 runs there
 * with Fast 2D on, which it keeps. KHDAYS_2D_SETTLE=0 or 1 says otherwise. */
static int settle_2d;

/* (asked of the device once, as it is taken: not from the drawing, where the game's thread froze now and then) */
static void list_flush_decide(void)
{
    const char *asked = SDL_getenv("KHDAYS_LIST_FLUSH");
    const char *settle = SDL_getenv("KHDAYS_2D_SETTLE");
    const char *name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device), SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    const int vulkan = SDL_strcmp(SDL_GetGPUDeviceDriver(device), "vulkan") == 0;
    list_flush = asked != NULL ? SDL_atoi(asked) != 0
                               : SDL_strcmp(SDL_GetGPUDeviceDriver(device), "direct3d12") == 0 &&
                                     SDL_strstr(name, "Intel") != NULL;
    settle_2d = settle != NULL ? SDL_atoi(settle) != 0 : vulkan && SDL_strstr(name, "Mali-G57") != NULL;
}
static uint32_t sent_flags[2], sent_wide[2]; /* each description's KD_FLAGS and KD_WIDE as the card was sent them */
/* ... its KD_BLEND, KD_COEF and KD_MASTER (spread2d.hlsl's PRE_OVER3D dots) */
static uint32_t sent_blend[2], sent_coef[2], sent_master[2];
static int pre_shared; /* pre2d is made for reading and writing (and atomics) in one pass: the list needs it */
/* The lower screen's rows past the DS's 192 (or under its frame) for a taller second display, composed
 * with some layers left out (host/screens/lower_layout.h): asked for, then drawn into `rows_texture`. */
static int rows_row0, rows_count, rows_scale, rows_drawn;
static uint32_t rows_off;
static SDL_GPUTexture *rows_texture;
static int screen_scale[2], screen_columns[2]; /* each one's scale and width in DS columns */
static SDL_Texture *wrapped[2];
static SDL_Renderer *wrapped_for[2];
static SDL_GPUTransferBuffer *upload;
static uint32_t upload_size;
/* The one-screen picture: its shader, its shapes and keys (each buffer grows to the most any frame
 * needed), and the picture. */
static SDL_GPUComputePipeline *onescreen;
static SDL_GPUComputePipeline *final2d; /* a CPU-composed screen's parts the 3D changes nothing of, or NULL */
static SDL_GPUComputePipeline *over2d; /* its parts with the 3D over one plain colour, or NULL */
static SDL_GPUComputePipeline *only3d_behind; /* only3d over a picture (quads_behind), or NULL */
static SDL_GPUComputePipeline *only3d; /* where nothing but the 3D shows (draw_only3d), or NULL */
static SDL_GPUComputePipeline *onescreen_plain; /* its part for the texels no shape reaches (Vulkan), or NULL */
static SDL_GPUBuffer *shape_buffer, *key_buffer, *piece_buffer;
static uint32_t shape_buffer_bytes, key_buffer_bytes, piece_buffer_bytes;
#define PIECE_BYTES 128u /* ui/composition.h KhdaysPiece: KHDAYS_PIECE_WORDS words */
#define BIN_TILE 64u     /* an animated picture's tiles, in its texels (bin_pieces) */

/* An animated picture's pieces sorted into tiles of BIN_TILE x BIN_TILE of its texels, for onescreen.hlsl
 * to test only the pieces over a texel's tile: each texel testing every piece (some 70 of the title's, at
 * some 2.4 million texels) held the Thor's card a second a picture. After the pieces in their buffer:
 * for each tile (rows of bin_tiles_x) the first of its pieces in the list and their count, then the list,
 * the pieces' numbers in their order (the order they are drawn in). */
static uint32_t *bins;
static uint32_t bins_room, bins_words, bin_tiles_x, bin_tiles_y;

/* The tiles piece `r` (its rectangle: x0, y0, x1, y1) lies over; 0 when none of it is in the picture. */
static int piece_tiles(const float *r, int picture_w, int picture_h, int *tx0, int *ty0, int *tx1, int *ty1)
{
    const float x0 = r[0] < r[2] ? r[0] : r[2], x1 = r[0] < r[2] ? r[2] : r[0];
    const float y0 = r[1] < r[3] ? r[1] : r[3], y1 = r[1] < r[3] ? r[3] : r[1];
    if (!(x1 > 0.0f && y1 > 0.0f && x0 < (float)picture_w && y0 < (float)picture_h)) {
        return 0;
    }
    *tx0 = x0 > 0.0f ? (int)(x0 / (float)BIN_TILE) : 0;
    *ty0 = y0 > 0.0f ? (int)(y0 / (float)BIN_TILE) : 0;
    *tx1 = SDL_min((int)((x1 - 0.001f) / (float)BIN_TILE), (int)bin_tiles_x - 1);
    *ty1 = SDL_min((int)((y1 - 0.001f) / (float)BIN_TILE), (int)bin_tiles_y - 1);
    return 1;
}

static int bin_pieces(const void *pieces, int count, int picture_w, int picture_h)
{
    const float *f = (const float *)pieces;
    uint32_t tiles, listed = 0, start = 0;
    int tx0, ty0, tx1, ty1;
    bin_tiles_x = ((uint32_t)SDL_max(picture_w, 1) + BIN_TILE - 1u) / BIN_TILE;
    bin_tiles_y = ((uint32_t)SDL_max(picture_h, 1) + BIN_TILE - 1u) / BIN_TILE;
    tiles = bin_tiles_x * bin_tiles_y;
    for (int i = 0; i < count; ++i) {
        if (piece_tiles(f + (size_t)i * (PIECE_BYTES / 4u), picture_w, picture_h, &tx0, &ty0, &tx1, &ty1)) {
            listed += (uint32_t)((tx1 - tx0 + 1) * (ty1 - ty0 + 1));
        }
    }
    bins_words = 2u * tiles + listed;
    if (bins_words > bins_room) {
        uint32_t *grown = (uint32_t *)SDL_realloc(bins, bins_words * 4u);
        if (grown == NULL) {
            bins_words = 0;
            return 0;
        }
        bins = grown;
        bins_room = bins_words;
    }
    /* each tile's count, then where its list starts, then the lists in the pieces' order */
    SDL_memset(bins, 0, 2u * tiles * 4u);
    for (int i = 0; i < count; ++i) {
        if (piece_tiles(f + (size_t)i * (PIECE_BYTES / 4u), picture_w, picture_h, &tx0, &ty0, &tx1, &ty1)) {
            for (int ty = ty0; ty <= ty1; ++ty) {
                for (int tx = tx0; tx <= tx1; ++tx) {
                    ++bins[2u * ((uint32_t)ty * bin_tiles_x + (uint32_t)tx) + 1u];
                }
            }
        }
    }
    for (uint32_t t = 0; t < tiles; ++t) {
        bins[2u * t] = start;
        start += bins[2u * t + 1u];
        bins[2u * t + 1u] = 0;
    }
    for (int i = 0; i < count; ++i) {
        if (piece_tiles(f + (size_t)i * (PIECE_BYTES / 4u), picture_w, picture_h, &tx0, &ty0, &tx1, &ty1)) {
            for (int ty = ty0; ty <= ty1; ++ty) {
                for (int tx = tx0; tx <= tx1; ++tx) {
                    const uint32_t t = (uint32_t)ty * bin_tiles_x + (uint32_t)tx;
                    bins[2u * tiles + bins[2u * t] + bins[2u * t + 1u]++] = (uint32_t)i;
                }
            }
        }
    }
    return 1;
}
static SDL_GPUTexture *picture;
static int picture_w, picture_h, picture_columns;
static SDL_Texture *picture_wrapped;
static SDL_Renderer *picture_for;
/* The composition's picture behind everything (`backdrop`), uploaded once, and a texel bound in
 * its place when there is none. */
static SDL_GPUTexture *no_backdrop;
/* The backdrops on the card: a few kept, so going back and forth between two (the title's menu and its new
 * game's dialogs: atlases of 13-17 MB) uploads neither again. Each known by its pixels' address, its size
 * and a sample of its texels (an address can be used again by another picture). */
#define BACKDROPS_KEPT 3
static struct {
    SDL_GPUTexture *texture;
    const uint8_t *of;
    int w, h;
    uint32_t sample;
    uint32_t used; /* backdrop_clock when last used */
} backdrops[BACKDROPS_KEPT];
static uint32_t backdrop_clock;
/* The 3D on both screens (Gfx_SetupSubScreenCapture): each game frame the DS captures engine A's
 * picture, and the next one engine B shows it on the other screen. The port's capture is at the DS's
 * size (display.c), so for that screen this keeps engine A's picture of the previous package when the
 * capture was in use, one for each screen it was on, and remembers the last package drawn and the one
 * before it. Which copy shows: two_screens.h. */
typedef struct CaptureCopy {
    SDL_GPUTexture *texture;
    int w, h, columns, ok;
    uint32_t frame; /* the package it is the picture of */
    int still;      /* kept as engine A left the screen, no capture in use before: a change of scene's still */
    Uint64 made_ns; /* when (SDL's ns) */
    SDL_Texture *wrapped;
    SDL_Renderer *wrapped_for;
} CaptureCopy;
static CaptureCopy capture_copy[2]; /* engine A's picture when it was on the upper screen, on the lower */
static void drop_capture_copy(CaptureCopy *k);
static uint32_t drawn_frame, drawn_before;
static int drawn_any, drawn_capture, drawn_upper, drawn_both, drawn_armed;
static KhdaysArmedSeen armed_seen; /* the last drawn package with a capture armed */
static uint32_t drawn_serial;      /* the last drawn package's 3D list (list3d_serial) */
static int drawn_whole;            /* it was drawn as two screens: engine A's whole */
/* The screen blends (a cut between an event's camera shots, Ov023_CmdStartScreenBlend): engine A shows a
 * VRAM bank while its picture, blended with that bank, is captured back into it. The port's capture is at
 * the DS's size, so each one is taken again here from what the window shows, and the bank shown from
 * that copy while the game's bank still holds the same capture (display.c package_capture). */
typedef struct HdBank {
    SDL_GPUTexture *texture;
    int w, h;
    uint32_t captures; /* the game's count of captures into the bank when this copy was taken */
    int ok;
    uint32_t taken_at; /* the package whose capture it took last (`taken`), drawn again between two packages */
    int taken;
} HdBank;
static SDL_GPUComputePipeline *capturer;
static HdBank hd_bank[4], hd_scratch, hd_source;
/* What the window shows: the screens and the picture made larger than shown (the internal resolution
 * rounded up, or above the window's) are shrunk on the card (shrink.hlsl) to `shown` window pixels a DS
 * pixel, into these: the window shows the picture at its own pixels rather than a smaller one
 * stretched. */
typedef struct Shrunk {
    SDL_GPUTexture *texture;
    int w, h;
    SDL_Texture *wrapped;
    SDL_Renderer *wrapped_for;
} Shrunk;
static SDL_GPUComputePipeline *shrinker;
static float shown; /* the window's pixels a DS pixel; 0: as made */
static Shrunk shrunk_screen[2], shrunk_picture;
static int screens_shrunk[2], picture_shrunk;   /* the last draw's were (each screen's apart) */
/* An animated picture alone drawn as quads instead (gpu_pieces.h): whether the last one was, its DS columns and
 * its wrapping (of which texture) */
static int quads_drawn, quads_columns;
static SDL_Texture *quads_wrapped;
static SDL_Renderer *quads_for;
static SDL_GPUTexture *quads_of;
static uint32_t version[KHDAYS_FRAME_2D_PAGES]; /* the change counts of the card's copy */
static int valid;
/* The Moogle Shop's screens composed apart (khdays_gfx_render_shop): by screen (0 the upper) and variant, the
 * description (its words changed, then the engine's palettes and elements, as desc[e]), the texture and its
 * wrapping, and the count of shop pictures when it was last composed (0: not now). */
static SDL_GPUBuffer *shop_desc[2][KHDAYS_SHOP_VARIANTS];
static uint32_t shop_desc_bytes[2][KHDAYS_SHOP_VARIANTS];
static SDL_GPUTexture *shop_screen[2][KHDAYS_SHOP_VARIANTS];
static SDL_Texture *shop_wrapped[2][KHDAYS_SHOP_VARIANTS];
static SDL_Renderer *shop_wrapped_for[2][KHDAYS_SHOP_VARIANTS];
static unsigned shop_made[2][KHDAYS_SHOP_VARIANTS];
static unsigned shop_pictures;
static int shop_scale;

static SDL_GPUBuffer *make_buffer(Uint32 size)
{
    SDL_GPUBufferCreateInfo info;
    SDL_zero(info);
    info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
    info.size = size;
    return SDL_CreateGPUBuffer(device, &info);
}

static SDL_GPUTexture *make_texture(SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage, int w, int h)
{
    SDL_GPUTextureCreateInfo info;
    SDL_zero(info);
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = (Uint32)w;
    info.height = (Uint32)h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    return SDL_CreateGPUTexture(device, &info);
}

static SDL_GPUComputePipeline *make_pipeline_rw(const unsigned char *dxil, unsigned dxil_size,
                                                const unsigned char *spirv, unsigned spirv_size,
                                                const unsigned char *msl, unsigned msl_size, const char *entry,
                                                int buffers, int textures, int rw_buffers, int uniforms)
{
    SDL_GPUComputePipelineCreateInfo info;
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
    SDL_zero(info);
    if (formats & SDL_GPU_SHADERFORMAT_DXIL) {
        info.code = dxil;
        info.code_size = dxil_size;
        info.format = SDL_GPU_SHADERFORMAT_DXIL;
    } else if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
        info.code = spirv;
        info.code_size = spirv_size;
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    } else if (formats & SDL_GPU_SHADERFORMAT_MSL) {
        info.code = msl;
        info.code_size = msl_size - 1; /* the text without its final zero */
        info.format = SDL_GPU_SHADERFORMAT_MSL;
    } else {
        SDL_SetError("the device takes none of the shader formats this build carries");
        return NULL;
    }
    info.entrypoint = entry;
    info.num_readonly_storage_buffers = (Uint32)buffers;
    info.num_readwrite_storage_textures = (Uint32)textures;
    info.num_readwrite_storage_buffers = (Uint32)rw_buffers;
    info.num_uniform_buffers = (Uint32)uniforms;
    info.threadcount_x = 8;
    info.threadcount_y = 8;
    info.threadcount_z = 1;
    return SDL_CreateGPUComputePipeline(device, &info);
}

static SDL_GPUComputePipeline *make_pipeline_of(const unsigned char *dxil, unsigned dxil_size,
                                                const unsigned char *spirv, unsigned spirv_size,
                                                const unsigned char *msl, unsigned msl_size, const char *entry,
                                                int buffers, int textures)
{
    return make_pipeline_rw(dxil, dxil_size, spirv, spirv_size, msl, msl_size, entry, buffers, textures, 0, 1);
}

static SDL_GPUComputePipeline *make_layers_pipeline(void)
{
    return make_pipeline_of(layers2d_cs_dxil, layers2d_cs_dxil_size, layers2d_cs_spirv, layers2d_cs_spirv_size,
                            layers2d_cs_msl, layers2d_cs_msl_size, LAYERS2D_CS_ENTRY, 8, 1);
}

/* What draws a frame with this description. */
static SDL_GPUComputePipeline *compose_for(uint32_t wide, uint32_t flags)
{
    if (compose != NULL) {
        return compose;
    }
    return wide != 0 ? compose_wide : (flags & KDF_SPLIT) != 0 ? compose_split : compose_plain;
}

/* ... when the 2D is composed once a DS pixel (compose2d_sparse.hlsl): whole where compose is whole, else in its
 * parts. Made the first time it is wanted, so a card that never composes so (below 3x) never makes it; NULL when
 * the card refused it (the screen is then composed as before). */
#if defined(__ANDROID__)
static SDL_GPUComputePipeline *make_compose_part(const char *which, const unsigned char *spirv, unsigned int size,
                                                 const char *entry);
#endif
static SDL_GPUComputePipeline *sparse_for(uint32_t wide, uint32_t flags)
{
    if (sparse_made == 0) {
        if (compose != NULL) {
            sparse_whole = make_pipeline_of(compose2d_sparse_cs_dxil, compose2d_sparse_cs_dxil_size,
                                            compose2d_sparse_cs_spirv, compose2d_sparse_cs_spirv_size,
                                            compose2d_sparse_cs_msl, compose2d_sparse_cs_msl_size,
                                            COMPOSE2D_SPARSE_CS_ENTRY, 8, 7);
            sparse_made = sparse_whole != NULL ? 1 : -1;
        } else {
#if defined(__ANDROID__)
            sparse_wide = make_compose_part("wide, a DS pixel at a time", compose2d_sparse_wide_cs_spirv,
                                            compose2d_sparse_wide_cs_spirv_size, COMPOSE2D_SPARSE_WIDE_CS_ENTRY);
            sparse_plain = make_compose_part("plain, a DS pixel at a time", compose2d_sparse_plain_cs_spirv,
                                             compose2d_sparse_plain_cs_spirv_size, COMPOSE2D_SPARSE_PLAIN_CS_ENTRY);
            sparse_split = make_compose_part("split, a DS pixel at a time", compose2d_sparse_split_cs_spirv,
                                             compose2d_sparse_split_cs_spirv_size, COMPOSE2D_SPARSE_SPLIT_CS_ENTRY);
            sparse_made = sparse_wide != NULL && sparse_plain != NULL && sparse_split != NULL ? 1 : -1;
#else
            sparse_made = -1;
#endif
        }
        fprintf(stderr, "host: the 2D's shader for a DS pixel at a time: %s\n",
                sparse_made > 0 ? "made" : "refused, the 2D composed as before");
    }
    if (sparse_made < 0) {
        return NULL;
    }
    if (sparse_whole != NULL) {
        return sparse_whole;
    }
    return wide != 0 ? sparse_wide : (flags & KDF_SPLIT) != 0 ? sparse_split : sparse_plain;
}

#if defined(__ANDROID__)
/* The whole shader takes Mali's compiler over 3 GB of the process's memory (a Mali-G57, measured 2026-11-03: it
 * fails, or the process is aborted with it, so it can't be tried first); the three parts peak at 220-580 MB
 * and 2-3 s each. */
/* An Adreno older than the 700s gets the parts as well: a Galaxy S10+'s 640 (driver 512.502, little memory
 * free) refused the whole shader, then a part after it; each part is a third of the compiler's work. */
#define PARTS_BELOW_ADRENO 700

static int compose_too_big_here(void)
{
    const char *name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device), SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    const char *adreno = SDL_strstr(name, "Adreno");
    int model = 0;
    while (adreno != NULL && *adreno != '\0' && (*adreno < '0' || *adreno > '9')) {
        ++adreno;
    }
    if (adreno != NULL) {
        model = SDL_atoi(adreno);
    }
    return SDL_strstr(name, "Mali") != NULL || (model > 0 && model < PARTS_BELOW_ADRENO);
}

/* One part of the shader, its result in the log (a player's log says which one the card refused). */
static SDL_GPUComputePipeline *make_compose_part(const char *which, const unsigned char *spirv, unsigned int size,
                                                 const char *entry)
{
    SDL_GPUComputePipeline *made = make_pipeline_of(NULL, 0, spirv, size, NULL, 1, entry, 8, 7);
    if (made == NULL) {
        fprintf(stderr, "host: the 2D's shader, part %s: refused (%s)\n", which, SDL_GetError());
    } else {
        fprintf(stderr, "host: the 2D's shader, part %s: made\n", which);
    }
    return made;
}

static void make_compose_parts(void)
{
    compose_wide = make_compose_part("wide", compose2d_wide_cs_spirv, compose2d_wide_cs_spirv_size,
                                     COMPOSE2D_WIDE_CS_ENTRY);
    compose_plain = make_compose_part("plain", compose2d_plain_cs_spirv, compose2d_plain_cs_spirv_size,
                                      COMPOSE2D_PLAIN_CS_ENTRY);
    compose_split = make_compose_part("split", compose2d_split_cs_spirv, compose2d_split_cs_spirv_size,
                                      COMPOSE2D_SPLIT_CS_ENTRY);
}
#endif

static SDL_GPUComputePipeline *make_pipeline(void)
{
    return make_pipeline_of(compose2d_cs_dxil, compose2d_cs_dxil_size, compose2d_cs_spirv, compose2d_cs_spirv_size,
                            compose2d_cs_msl, compose2d_cs_msl_size, COMPOSE2D_CS_ENTRY, 8, 7);
}

static void drop_shrunk(Shrunk *s)
{
    if (s->wrapped != NULL)
        SDL_DestroyTexture(s->wrapped);
    if (s->texture != NULL)
        SDL_ReleaseGPUTexture(device, s->texture);
    SDL_zerop(s);
}

static void drop_hd_bank(HdBank *b)
{
    if (b->texture != NULL)
        SDL_ReleaseGPUTexture(device, b->texture);
    SDL_zerop(b);
}

/* Makes sure `b` has a texture of w x h (its contents are not kept when it is made again). */
static int ensure_hd_bank(HdBank *b, int w, int h)
{
    if (b->texture != NULL && b->w == w && b->h == h) {
        return 1;
    }
    drop_hd_bank(b);
    b->texture = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                              SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, w, h);
    b->w = b->texture != NULL ? w : 0;
    b->h = b->texture != NULL ? h : 0;
    return b->texture != NULL;
}

/* `from` copied to `to` (w x h) by the capture's shader (EVA 16, EVB 0: source A's colour as it is, alpha 1), in a
 * compute pass. Not a copy pass: `from` or `to` (the picture, a screen) was just written by a compute pass, and on the
 * Mali-G76 (driver r26) a copy recorded after it in the same command buffer was overwritten by that pass's later
 * workgroups -- a screen blend's bank shown over the one-screen picture came out as the new shot with 8x8 blocks
 * of the blend, on the frames with no capture. Compute after compute keeps its order there, as every other pass
 * here relies on. */
static void copy_texture(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *from, SDL_GPUTexture *to, int w, int h)
{
    struct {
        Uint32 width, height, eva, evb;
    } params = {(Uint32)w, (Uint32)h, 16u, 0u};
    SDL_GPUStorageTextureReadWriteBinding io[3];
    SDL_GPUComputePass *pass;
    if (capturer == NULL) {
        /* (no capture shader on this card: a copy pass, as before) */
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureLocation a, b;
        SDL_zero(a);
        SDL_zero(b);
        a.texture = from;
        b.texture = to;
        SDL_CopyGPUTextureToTexture(copy, &a, &b, (Uint32)w, (Uint32)h, 1, false);
        SDL_EndGPUCopyPass(copy);
        return;
    }
    SDL_zeroa(io);
    io[0].texture = from;        /* read only */
    io[1].texture = no_backdrop; /* not read (EVB 0) */
    io[2].texture = to;
    pass = SDL_BeginGPUComputePass(cmd, io, 3, NULL, 0);
    SDL_BindGPUComputePipeline(pass, capturer);
    SDL_PushGPUComputeUniformData(cmd, 0, &params, sizeof(params));
    SDL_DispatchGPUCompute(pass, (Uint32)(w + 7) / 8, (Uint32)(h + 7) / 8, 1);
    SDL_EndGPUComputePass(pass);
}

/* What a package asks of the screen blends: the bank engine A shows from its copy (-1 none), that copy
 * made now from this frame (`seed`), the capture taken again into bank `capture` (-1 none), reading bank
 * `source_b` (-1 none), with EVA and EVB. */
typedef struct CapturePlan {
    int show, seed, capture, source_b;
    uint32_t eva, evb;
    int paused; /* the Menu Overhaul's pause is up over the bank shown: engine A's layers instead */
} CapturePlan;

static void plan_capture(const KhdaysFramePackage *p, CapturePlan *plan)
{
    const uint32_t flags = p->desc2d[0][KD_FLAGS], cnt = p->dispcapcnt, display = flags & KDF_DISPLAY_MASK;
    const int bank = (int)(p->desc2d[0][KD_VRAM] & 3u); /* engine A's VRAM block: shown, and source B */
    const HdBank *copy = &hd_bank[bank];
    const int intact = (p->bank_intact >> bank) & 1u, plain = p->bank_plain[bank] != 0u;
    int current, seed;
    plan->show = plan->capture = plan->source_b = -1;
    plan->seed = 0;
    plan->eva = plan->evb = 0;
    plan->paused = 0;
    /* engine A shows its layers or a bank (the VRAM display mode), its 3D in BG0 for the capture to
     * take; a blend's first capture comes while it still shows its layers */
    if (capturer == NULL || (display != 1u && display != 2u) || (flags & KDF_FORCED_BLANK) ||
        !(flags & KDF_BG0_IS_3D) || !(flags & (1u << KDF_BG_ON_SHIFT))) {
        return;
    }
    /* a scene paused in its camera's blend with the window's KH2 pause up: the bank holds the game's own
     * pause (captured with it), so engine A's layers are shown instead, its pause left out of them; the
     * scene is still, the blend held */
    if (display == 2u && khdays_game_pause_kh2_showing()) {
        plan->paused = 1;
        return;
    }
    /* the copy is of this blend: taken at its first capture or after, though the window may have missed
     * some since (a package it never drew); else, when the bank holds that first capture alone (engine A's
     * picture a VBlank before), it is made again from this frame */
    /* (or of this very package's capture, the package drawn again -- a picture between two packages on a
     * screen faster than the game: without it the bank was shown at the DS's size, 4:3 between black bars
     * in a wider picture, every other picture of a camera's blend) */
    const int again = copy->ok && copy->taken && copy->taken_at == p->frame;
    current = intact && plain && copy->ok &&
              ((copy->captures >= p->bank_plain[bank] && copy->captures <= p->bank_captures[bank]) || again);
    seed = !current && intact && plain && p->bank_plain[bank] == p->bank_captures[bank];
    if (display == 2u && (current || seed)) {
        plan->show = bank;
        plan->seed = seed;
    }
    /* a whole screen (256 x 192) at offset 0, of engine A's layers: not its 3D alone, nor the main
     * memory display's FIFO */
    if ((cnt & 0x80000000u) && ((cnt >> 20) & 3u) == 3u && ((cnt >> 18) & 3u) == 0u && ((cnt >> 26) & 3u) == 0u &&
        !(cnt & (3u << 24))) {
        const uint32_t mode = (cnt >> 29) & 3u; /* 0 source A, 1 source B, 2-3 both */
        const uint32_t eva = (cnt & 31u) > 16u ? 16u : cnt & 31u,
                       evb = ((cnt >> 8) & 31u) > 16u ? 16u : (cnt >> 8) & 31u;
        plan->eva = mode == 0 ? 16u : mode == 1 ? 0u : eva;
        plan->evb = mode == 0 ? 0u : mode == 1 ? 16u : evb;
        const HdBank *into = &hd_bank[(cnt >> 16) & 3u];
        /* (taken once a package: drawn again, the blend would go a step further each time) */
        if ((plan->evb == 0u || plan->show == bank || current) &&
            !(into->ok && into->taken && into->taken_at == p->frame)) {
            plan->capture = (int)((cnt >> 16) & 3u);
            plan->source_b = plan->evb != 0u ? bank : -1;
        }
    }
}

/* Whether engine A is composed as its layers and 3D though it shows a bank: the capture takes them,
 * or the bank's copy covers them. */
static int plan_layers(const KhdaysFramePackage *p, const CapturePlan *plan)
{
    return (p->desc2d[0][KD_FLAGS] & KDF_DISPLAY_MASK) == 2u && (plan->show >= 0 || plan->capture >= 0 || plan->paused);
}

int khdays_gfx_render_capture_frame(const KhdaysFramePackage *p)
{
    CapturePlan plan;
    plan_capture(p, &plan);
    return plan_layers(p, &plan);
}

/* KHDAYS_TRACE_CAPTURE: what each screen blend's frame shows and takes. */
static int trace_capture(void)
{
    static int on = -1;
    if (on < 0) {
        on = SDL_getenv("KHDAYS_TRACE_CAPTURE") != NULL;
    }
    return on;
}

/* After engine A was composed as its layers into `target` (w x h): the bank it shows over it from the
 * copy, and the capture taken again from what was composed. */
static void take_capture(SDL_GPUCommandBuffer *cmd, const KhdaysFramePackage *p, const CapturePlan *plan,
                         SDL_GPUTexture *target, int w, int h)
{
    int show = plan->show;
    SDL_GPUTexture *a = target;
    HdBank *dest = plan->capture >= 0 ? &hd_bank[plan->capture] : NULL;
    if (show >= 0 && (plan->seed || hd_bank[show].w != w || hd_bank[show].h != h)) {
        /* the copy made from this frame (what was composed already shows it): the bank holds engine A's
         * picture of a VBlank before, or its copy is of another size */
        HdBank *made = &hd_bank[show];
        made->ok = ensure_hd_bank(made, w, h);
        if (made->ok) {
            copy_texture(cmd, target, made->texture, w, h);
            made->captures = p->bank_captures[show];
            made->taken = 0;
        }
        show = -1;
    }
    if (dest != NULL && plan->source_b >= 0 &&
        (!hd_bank[plan->source_b].ok || hd_bank[plan->source_b].w != w || hd_bank[plan->source_b].h != h)) {
        dest->ok = 0; /* source B has no copy of this size */
        dest = NULL;
    }
    if (dest != NULL && show >= 0) {
        /* source A, before the bank shown covers it */
        if (ensure_hd_bank(&hd_source, w, h)) {
            copy_texture(cmd, target, hd_source.texture, w, h);
            a = hd_source.texture;
        } else {
            dest->ok = 0;
            dest = NULL;
        }
    }
    if (show >= 0) {
        copy_texture(cmd, hd_bank[show].texture, target, w, h);
    }
    if (trace_capture()) {
        fprintf(stderr, "capture: frame %u, %dx%d, bank %d %s, takes into %d (EVA %u, EVB %u, source B %d)\n", p->frame,
                w, h, plan->show,
                show >= 0         ? "shown from its copy"
                : plan->show >= 0 ? "shown, its copy made from this frame"
                                  : "not shown",
                dest != NULL ? plan->capture : -1, plan->eva, plan->evb, plan->source_b);
    }
    if (dest != NULL && ensure_hd_bank(&hd_scratch, w, h)) {
        struct {
            Uint32 width, height, eva, evb;
        } params = {(Uint32)w, (Uint32)h, plan->eva, plan->evb};
        SDL_GPUStorageTextureReadWriteBinding io[3];
        SDL_GPUComputePass *pass;
        HdBank done;
        SDL_zeroa(io);
        io[0].texture = a;                                                                   /* read only */
        io[1].texture = plan->source_b >= 0 ? hd_bank[plan->source_b].texture : no_backdrop; /* read only */
        io[2].texture = hd_scratch.texture;
        pass = SDL_BeginGPUComputePass(cmd, io, 3, NULL, 0);
        SDL_BindGPUComputePipeline(pass, capturer);
        SDL_PushGPUComputeUniformData(cmd, 0, &params, sizeof(params));
        SDL_DispatchGPUCompute(pass, (Uint32)(w + 7) / 8, (Uint32)(h + 7) / 8, 1);
        SDL_EndGPUComputePass(pass);
        /* the blend becomes the bank's copy; its old texture the next scratch */
        done = hd_scratch;
        hd_scratch = *dest;
        *dest = done;
        dest->captures = p->bank_captures[plan->capture] + 1u;
        dest->ok = 1;
        dest->taken_at = p->frame;
        dest->taken = 1;
    } else if (dest != NULL) {
        dest->ok = 0;
    }
}

/* `big` (w x h, `columns` DS columns wide) shrunk to the size shown into `s`, made again when its
 * size changes; in `cmd`. 0 when it is not shown smaller than made, or the texture could not be
 * made. */
static int shrink(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *big, int w, int h, int columns, Shrunk *s)
{
    const int sw = SDL_min((int)SDL_lroundf((float)columns * shown), w);
    const int sh = SDL_min((int)SDL_lroundf((float)KHDAYS_FRAME_H * shown), h);
    struct {
        Uint32 width, height, big_width, big_height;
    } params = {(Uint32)sw, (Uint32)sh, (Uint32)w, (Uint32)h};
    if (sw < 1 || sh < 1 || (sw == w && sh == h)) {
        return 0;
    }
    SDL_GPUStorageTextureReadWriteBinding io[2];
    SDL_GPUComputePass *pass;
    if (s->texture == NULL || s->w != sw || s->h != sh) {
        drop_shrunk(s);
        s->texture = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                  SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, sw, sh);
        if (s->texture == NULL) {
            return 0;
        }
        s->w = sw;
        s->h = sh;
    }
    SDL_zeroa(io);
    io[0].texture = big; /* read only */
    io[1].texture = s->texture;
    io[1].cycle = true;
    pass = SDL_BeginGPUComputePass(cmd, io, 2, NULL, 0);
    SDL_BindGPUComputePipeline(pass, shrinker);
    SDL_PushGPUComputeUniformData(cmd, 0, &params, sizeof(params));
    if (!gpu_skip("shrink"))
        SDL_DispatchGPUCompute(pass, (Uint32)(sw + 7) / 8, (Uint32)(sh + 7) / 8, 1);
    SDL_EndGPUComputePass(pass);
    return 1;
}

/* A card texture (w x h) as a texture of `renderer`, made once for it (in `made`, `made_for`). */
static SDL_Texture *wrap(SDL_Renderer *renderer, SDL_GPUTexture *texture, int w, int h, SDL_Texture **made,
                         SDL_Renderer **made_for)
{
    if (*made == NULL || *made_for != renderer) {
        const SDL_PropertiesID props = SDL_CreateProperties();
        if (*made != NULL) {
            SDL_DestroyTexture(*made);
        }
        SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, texture);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_ABGR8888);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
        SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, h);
        *made = SDL_CreateTextureWithProperties(renderer, props);
        SDL_DestroyProperties(props);
        if (*made == NULL) {
            return NULL;
        }
        SDL_SetTextureBlendMode(*made, SDL_BLENDMODE_NONE);
        *made_for = renderer;
    }
    return *made;
}

void khdays_gfx_render_set_shown(float pixels_per_ds_pixel)
{
    shown = pixels_per_ds_pixel > 0.0f ? pixels_per_ds_pixel : 0.0f;
}

int khdays_gfx_render_open(SDL_GPUDevice *d)
{
    int ok;
    device = d;
    list_flush_decide();
#if defined(__ANDROID__)
    if (compose_too_big_here()) {
        make_compose_parts();
    } else {
        compose = make_pipeline();
        if (compose == NULL) {
            /* another card's compiler refused it as well: the parts, as on a Mali */
            fprintf(stderr, "host: the 2D's shader cannot be made whole here (%s): in three parts\n",
                    SDL_GetError());
            make_compose_parts();
        }
    }
#else
    compose = make_pipeline();
#endif
    shrinker = make_pipeline_of(shrink_cs_dxil, shrink_cs_dxil_size, shrink_cs_spirv, shrink_cs_spirv_size,
                                shrink_cs_msl, shrink_cs_msl_size, SHRINK_CS_ENTRY, 0, 2);
    onescreen = make_pipeline_of(onescreen_cs_dxil, onescreen_cs_dxil_size, onescreen_cs_spirv, onescreen_cs_spirv_size,
                                 onescreen_cs_msl, onescreen_cs_msl_size, ONESCREEN_CS_ENTRY, 4, 8);
    onescreen_plain = (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) != 0
                          ? make_pipeline_of(NULL, 0, onescreen_plain_cs_spirv, onescreen_plain_cs_spirv_size, NULL, 1,
                                             ONESCREEN_PLAIN_CS_ENTRY, 4, 8)
                          : NULL; /* (without it the whole shader draws those texels, with no shapes) */
    final2d = make_pipeline_of(final2d_cs_dxil, final2d_cs_dxil_size, final2d_cs_spirv, final2d_cs_spirv_size,
                               final2d_cs_msl, final2d_cs_msl_size, FINAL2D_CS_ENTRY, 1, 1); /* (without it records2d.hlsl) */
    over2d = make_pipeline_of(over2d_cs_dxil, over2d_cs_dxil_size, over2d_cs_spirv, over2d_cs_spirv_size, over2d_cs_msl,
                              over2d_cs_msl_size, OVER2D_CS_ENTRY, 1, 2); /* (the same) */
    only3d_behind = make_pipeline_of(only3d_behind_cs_dxil, only3d_behind_cs_dxil_size, only3d_behind_cs_spirv,
                                     only3d_behind_cs_spirv_size, only3d_behind_cs_msl, only3d_behind_cs_msl_size,
                                     ONLY3D_BEHIND_CS_ENTRY, 0, 3); /* (without it onescreen.hlsl) */
    only3d = make_pipeline_of(only3d_cs_dxil, only3d_cs_dxil_size, only3d_cs_spirv, only3d_cs_spirv_size, only3d_cs_msl,
                              only3d_cs_msl_size, ONLY3D_CS_ENTRY, 0, 2); /* (without it the others draw its parts) */
    /* without it the screen blends show the DS's bank, as before */
    capturer = make_pipeline_of(capture_cs_dxil, capture_cs_dxil_size, capture_cs_spirv, capture_cs_spirv_size,
                                capture_cs_msl, capture_cs_msl_size, CAPTURE_CS_ENTRY, 0, 3);
    shape_buffer_bytes = KO_WORDS * 4u * 64u;
    key_buffer_bytes = 256u;
    piece_buffer_bytes = PIECE_BYTES * 64u;
    shape_buffer = make_buffer(shape_buffer_bytes);
    key_buffer = make_buffer(key_buffer_bytes);
    piece_buffer = make_buffer(piece_buffer_bytes);
    no_backdrop = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                               SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, 1, 1);
    ok = (compose != NULL || (compose_wide != NULL && compose_plain != NULL && compose_split != NULL)) &&
         onescreen != NULL && shape_buffer != NULL && key_buffer != NULL && piece_buffer != NULL &&
         no_backdrop != NULL;
    for (int a = 0; a < AREAS; ++a) {
        memory[a] = make_buffer(area_bytes(a));
        ok = ok && memory[a] != NULL;
    }
    /* the DS-sized pass's verdicts are read back through a read-write binding: SDL asks for simultaneous read and
     * write for that, where the card has it */
    const SDL_GPUTextureUsageFlags pre_usage =
        SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_R32_UINT, SDL_GPU_TEXTURETYPE_2D,
                                     SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE)
            ? SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE
            : SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
    pre_shared = (pre_usage & SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE) != 0;
    for (int e = 0; e < 2; ++e) {
        desc[e] = make_buffer(DESC_BYTES + SPRITE_ROW_BYTES);
        desc_bytes[e] = DESC_BYTES + SPRITE_ROW_BYTES;

        dummy3d[e] = make_texture(SDL_GPU_TEXTUREFORMAT_R32_UINT, SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, 1, 1);
        layers1x[e] = make_texture(SDL_GPU_TEXTUREFORMAT_R32_UINT, SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE,
                                   KHDAYS_FRAME_W, 4 * KHDAYS_FRAME_H);
        dummy_hud[e] = make_texture(SDL_GPU_TEXTUREFORMAT_R32_UINT, SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, 1, 1);
        /* the verdicts' rows, then spread2d.hlsl's list (gfx/spread2d.h) */
        pre2d[e] = make_texture(SDL_GPU_TEXTUREFORMAT_R32_UINT, pre_usage, 2 * PRE_COLUMNS,
                                4 * KHDAYS_FRAME_H + (int)(SPREAD_LIST_ROWS + SPREAD_FLAG_ROWS));
        ok = ok && desc[e] != NULL && dummy3d[e] != NULL && dummy_hud[e] != NULL && layers1x[e] != NULL &&
             pre2d[e] != NULL;
    }
    layers_pipeline = make_layers_pipeline();
    ok = ok && layers_pipeline != NULL;
    /* without them the 2D is composed as before (sparse_now) */
    spread_pipeline = make_pipeline_rw(spread2d_cs_dxil, spread2d_cs_dxil_size, spread2d_cs_spirv,
                                       spread2d_cs_spirv_size, spread2d_cs_msl, spread2d_cs_msl_size,
                                       SPREAD2D_CS_ENTRY, 0, 6, 1, 2);
    for (int e = 0; e < 2; ++e) {
        SDL_GPUBufferCreateInfo info;
        SDL_zero(info);
        info.usage = SDL_GPU_BUFFERUSAGE_INDIRECT | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        info.size = 16;
        spread_groups[e] = SDL_CreateGPUBuffer(device, &info);
    }
    if (spread_pipeline == NULL || spread_groups[0] == NULL || spread_groups[1] == NULL) {
        fprintf(stderr, "host: the 2D a DS dot at a time: refused (%s); composed at each output pixel\n",
                SDL_GetError());
    }
    layer3d = make_buffer(KHDAYS_FRAME_PIXELS * 4);
    ok = ok && layer3d != NULL && khdays_gpu_hd_open(d);
    ok = ok && khdays_sequence_gpu_open(d);
    (void)khdays_gpu_pieces_open(d); /* (without it onescreen.hlsl draws the animated pictures) */
    valid = 0;
    if (!ok) {
        char why[256];
        SDL_strlcpy(why, SDL_GetError(), sizeof(why));
        /* which of its passes the card refused, for a player's log */
        fprintf(stderr, "host: the port's 2D: compose %s, onescreen %s, layers %s\n",
                compose != NULL                                                        ? "made"
                : compose_wide != NULL && compose_plain != NULL && compose_split != NULL ? "made in parts"
                                                                                        : "refused",
                onescreen != NULL ? "made" : "refused", layers_pipeline != NULL ? "made" : "refused");
        khdays_gfx_render_close();
        SDL_SetError("%s", why);
        return 0;
    }
    return 1;
}

static void forget_kept(void); /* (kept_screen, below) */

#define ONE_READS 64

/* What engine e's records on the card were made of: unchanged, they are used again (the 3D alone moved). */
typedef struct CpuKept {
    int scale, columns, parts[ONE_READS][4], part_count;
    int with3d;
    uint32_t versions; /* of the pictures it was made from */
} CpuKept;
static struct {
    int ok, stale;
    CpuKept how;
} cpu_kept[2];
static SDL_GPUTexture *cpu_shown[2]; /* the engine's screen when the last thing drawn in it is the CPU's picture */

static void cpu_close(void);

static void drop_screens(void)
{
    forget_kept(); /* the screens kept were these textures' */
    for (int e = 0; e < 2; ++e) {
        if (wrapped[e] != NULL) {
            SDL_DestroyTexture(wrapped[e]);
            wrapped[e] = NULL;
        }
        wrapped_for[e] = NULL;
        if (screen[e] != NULL) {
            SDL_ReleaseGPUTexture(device, screen[e]);
            screen[e] = NULL;
        }
    }
    screen_scale[0] = screen_scale[1] = 0;
    screen_columns[0] = screen_columns[1] = 0;
    if (rows_texture != NULL) {
        SDL_ReleaseGPUTexture(device, rows_texture);
        rows_texture = NULL;
    }
    rows_scale = 0;
    rows_drawn = 0;
}

static void drop_shop_screens(void)
{
    for (int s = 0; s < 2; ++s) {
        for (int v = 0; v < KHDAYS_SHOP_VARIANTS; ++v) {
            if (shop_wrapped[s][v] != NULL) {
                SDL_DestroyTexture(shop_wrapped[s][v]);
            }
            shop_wrapped[s][v] = NULL;
            shop_wrapped_for[s][v] = NULL;
            if (shop_screen[s][v] != NULL) {
                SDL_ReleaseGPUTexture(device, shop_screen[s][v]);
            }
            shop_screen[s][v] = NULL;
            shop_made[s][v] = 0;
        }
    }
    shop_scale = 0;
}

static void drop_shop(void)
{
    drop_shop_screens();
    for (int s = 0; s < 2; ++s) {
        for (int v = 0; v < KHDAYS_SHOP_VARIANTS; ++v) {
            if (shop_desc[s][v] != NULL) {
                SDL_ReleaseGPUBuffer(device, shop_desc[s][v]);
            }
            shop_desc[s][v] = NULL;
            shop_desc_bytes[s][v] = 0;
        }
    }
}

static int sparse_now(void);

void khdays_gfx_render_make_the_rest(void)
{
    if (device != NULL && sparse_now()) {
        (void)sparse_for(0u, 0u); /* all its forms at once (sparse_for makes them together) */
    }
}

void khdays_gfx_render_close(void)
{
    khdays_sequence_gpu_close();
    if (device == NULL) {
        return;
    }
    if (quads_wrapped != NULL)
        SDL_DestroyTexture(quads_wrapped);
    quads_wrapped = NULL;
    quads_for = NULL;
    quads_of = NULL;
    quads_drawn = 0;
    khdays_gpu_pieces_close();
    cpu_close();
    drop_screens();
    drop_shop();
    drop_shrunk(&shrunk_screen[0]);
    drop_shrunk(&shrunk_screen[1]);
    drop_shrunk(&shrunk_picture);
    screens_shrunk[0] = screens_shrunk[1] = picture_shrunk = 0;
    if (shrinker != NULL)
        SDL_ReleaseGPUComputePipeline(device, shrinker);
    shrinker = NULL;
    drop_capture_copy(&capture_copy[0]);
    drop_capture_copy(&capture_copy[1]);
    drawn_any = 0;
    armed_seen.valid = 0;
    for (int b = 0; b < 4; ++b) {
        drop_hd_bank(&hd_bank[b]);
    }
    drop_hd_bank(&hd_scratch);
    drop_hd_bank(&hd_source);
    if (capturer != NULL)
        SDL_ReleaseGPUComputePipeline(device, capturer);
    capturer = NULL;
    if (picture_wrapped != NULL)
        SDL_DestroyTexture(picture_wrapped);
    if (picture != NULL)
        SDL_ReleaseGPUTexture(device, picture);
    picture_wrapped = NULL;
    picture_for = NULL;
    picture = NULL;
    picture_w = picture_h = picture_columns = 0;
    if (onescreen != NULL)
        SDL_ReleaseGPUComputePipeline(device, onescreen);
    if (final2d != NULL) {
        SDL_ReleaseGPUComputePipeline(device, final2d);
        final2d = NULL;
    }
    if (over2d != NULL) {
        SDL_ReleaseGPUComputePipeline(device, over2d);
        over2d = NULL;
    }
    if (only3d_behind != NULL) {
        SDL_ReleaseGPUComputePipeline(device, only3d_behind);
        only3d_behind = NULL;
    }
    if (only3d != NULL) {
        SDL_ReleaseGPUComputePipeline(device, only3d);
        only3d = NULL;
    }
    if (onescreen_plain != NULL) {
        SDL_ReleaseGPUComputePipeline(device, onescreen_plain);
        onescreen_plain = NULL;
    }
    for (int i = 0; i < BACKDROPS_KEPT; ++i) {
        if (backdrops[i].texture != NULL)
            SDL_ReleaseGPUTexture(device, backdrops[i].texture);
    }
    SDL_zeroa(backdrops);
    if (no_backdrop != NULL)
        SDL_ReleaseGPUTexture(device, no_backdrop);
    no_backdrop = NULL;
    if (shape_buffer != NULL)
        SDL_ReleaseGPUBuffer(device, shape_buffer);
    if (key_buffer != NULL)
        SDL_ReleaseGPUBuffer(device, key_buffer);
    if (piece_buffer != NULL)
        SDL_ReleaseGPUBuffer(device, piece_buffer);
    piece_buffer = NULL;
    onescreen = NULL;
    shape_buffer = key_buffer = NULL;
    if (compose != NULL)
        SDL_ReleaseGPUComputePipeline(device, compose);
    compose = NULL;
    if (compose_wide != NULL)
        SDL_ReleaseGPUComputePipeline(device, compose_wide);
    if (compose_plain != NULL)
        SDL_ReleaseGPUComputePipeline(device, compose_plain);
    if (compose_split != NULL)
        SDL_ReleaseGPUComputePipeline(device, compose_split);
    compose_wide = compose_plain = compose_split = NULL;
    {
        SDL_GPUComputePipeline **made[4] = {&sparse_whole, &sparse_wide, &sparse_plain, &sparse_split};
        for (int k = 0; k < 4; ++k) {
            if (*made[k] != NULL)
                SDL_ReleaseGPUComputePipeline(device, *made[k]);
            *made[k] = NULL;
        }
        sparse_made = 0;
    }
    for (int a = 0; a < AREAS; ++a) {
        if (memory[a] != NULL)
            SDL_ReleaseGPUBuffer(device, memory[a]);
        memory[a] = NULL;
    }
    for (int e = 0; e < 2; ++e) {
        if (desc[e] != NULL)
            SDL_ReleaseGPUBuffer(device, desc[e]);
        if (dummy3d[e] != NULL)
            SDL_ReleaseGPUTexture(device, dummy3d[e]);
        if (layers1x[e] != NULL)
            SDL_ReleaseGPUTexture(device, layers1x[e]);
        if (pre2d[e] != NULL)
            SDL_ReleaseGPUTexture(device, pre2d[e]);
        pre2d[e] = NULL;
        if (dummy_hud[e] != NULL)
            SDL_ReleaseGPUTexture(device, dummy_hud[e]);
        desc[e] = NULL;
        dummy3d[e] = NULL;
        dummy_hud[e] = NULL;
        layers1x[e] = NULL;
    }
    if (layers_pipeline != NULL)
        SDL_ReleaseGPUComputePipeline(device, layers_pipeline);
    layers_pipeline = NULL;
    if (spread_pipeline != NULL)
        SDL_ReleaseGPUComputePipeline(device, spread_pipeline);
    spread_pipeline = NULL;
    for (int e = 0; e < 2; ++e) {
        if (spread_groups[e] != NULL)
            SDL_ReleaseGPUBuffer(device, spread_groups[e]);
        spread_groups[e] = NULL;
    }
    if (layer3d != NULL)
        SDL_ReleaseGPUBuffer(device, layer3d);
    if (upload != NULL)
        SDL_ReleaseGPUTransferBuffer(device, upload);
    compose = NULL;
    layer3d = NULL;
    upload = NULL;
    upload_size = 0;
    device = NULL;
}

/* Each engine's screen at its own scale (engine A's `scale_a`, B's `scale_b`), made again when either changes. */
static int screens(int scale_a, int scale_b, int columns_a)
{
    if (scale_a != screen_scale[0] || scale_b != screen_scale[1] || columns_a != screen_columns[0]) {
        drop_screens();
        for (int e = 0; e < 2; ++e) {
            const int columns = e == 0 ? columns_a : KHDAYS_FRAME_W;
            const int scale = e == 0 ? scale_a : scale_b;
            cpu_kept[e].ok = 0; /* (a picture the CPU made is not in the new one) */
            screen[e] = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                     SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE,
                                     columns * scale, KHDAYS_FRAME_H * scale);
            screen_columns[e] = columns;
            if (screen[e] == NULL) {
                char why[256];
                SDL_strlcpy(why, SDL_GetError(), sizeof(why));
                drop_screens();
                SDL_SetError("%s", why);
                return 0;
            }
        }
        screen_scale[0] = scale_a;
        screen_scale[1] = scale_b;
    }
    return 1;
}

static uint32_t io32(const uint8_t *io3d, unsigned offset)
{
    return (uint32_t)io3d[offset] | (uint32_t)io3d[offset + 1] << 8 | (uint32_t)io3d[offset + 2] << 16 |
           (uint32_t)io3d[offset + 3] << 24;
}

/* Which area a page is in, and its offset there. */
static int area_of(int page, uint32_t *offset)
{
    for (int a = 0; a < AREAS; ++a) {
        if (page >= area[a].first && page < area[a].first + area[a].pages) {
            *offset = (uint32_t)(page - area[a].first) * PAGE;
            return a;
        }
    }
    return -1;
}

/* Makes sure the composition's backdrop is on the card (uploaded the first time it is seen);
 * returns its texture, or the stand-in texel when there is none or it cannot be (said). */
static SDL_GPUTexture *backdrop_on_card(SDL_GPUCommandBuffer *cmd, const KhdaysOneScreenDraw *one)
{
    SDL_GPUTransferBufferCreateInfo info;
    SDL_GPUTransferBuffer *transfer;
    SDL_GPUTextureTransferInfo src;
    SDL_GPUTextureRegion dst;
    SDL_GPUCopyPass *copy;
    void *mapped;
    const Uint32 bytes = (Uint32)one->backdrop_w * (Uint32)one->backdrop_h * 4u;
    uint32_t sample = 2166136261u;
    int slot = 0;
    if (one->backdrop == NULL || one->backdrop_w <= 0 || one->backdrop_h <= 0) {
        return no_backdrop;
    }
    for (Uint32 k = 0; k < 64; ++k) {
        /* 64 texels spread over it (FNV-1a) */
        const Uint32 at = (Uint32)(((uint64_t)bytes / 4u - 1u) * k / 63u) * 4u;
        uint32_t texel;
        SDL_memcpy(&texel, one->backdrop + at, 4);
        sample = (sample ^ texel) * 16777619u;
    }
    ++backdrop_clock;
    for (int i = 0; i < BACKDROPS_KEPT; ++i) {
        if (backdrops[i].texture != NULL && backdrops[i].of == one->backdrop && backdrops[i].w == one->backdrop_w &&
            backdrops[i].h == one->backdrop_h && backdrops[i].sample == sample) {
            backdrops[i].used = backdrop_clock;
            return backdrops[i].texture;
        }
        if (backdrops[i].texture == NULL ||
            (backdrops[slot].texture != NULL && backdrops[i].used < backdrops[slot].used)) {
            slot = i; /* an empty one, else the one used longest ago */
        }
    }
    if (backdrops[slot].texture != NULL) {
        SDL_ReleaseGPUTexture(device, backdrops[slot].texture);
    }
    backdrops[slot].of = one->backdrop;
    backdrops[slot].w = one->backdrop_w;
    backdrops[slot].h = one->backdrop_h;
    backdrops[slot].sample = sample;
    backdrops[slot].used = backdrop_clock;
    backdrops[slot].texture = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                           SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE,
                                           one->backdrop_w, one->backdrop_h);
    SDL_GPUTexture *const backdrop_texture = backdrops[slot].texture;
    SDL_zero(info);
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = bytes;
    transfer = backdrop_texture != NULL ? SDL_CreateGPUTransferBuffer(device, &info) : NULL;
    mapped = transfer != NULL ? SDL_MapGPUTransferBuffer(device, transfer, false) : NULL;
    if (mapped == NULL) {
        fprintf(stderr, "one screen: the backdrop (%dx%d) cannot go to the graphics card: %s\n", one->backdrop_w,
                one->backdrop_h, SDL_GetError());
        if (transfer != NULL)
            SDL_ReleaseGPUTransferBuffer(device, transfer);
        if (backdrop_texture != NULL)
            SDL_ReleaseGPUTexture(device, backdrop_texture);
        backdrops[slot].texture = NULL;
        return no_backdrop;
    }
    SDL_memcpy(mapped, one->backdrop, bytes);
    SDL_UnmapGPUTransferBuffer(device, transfer);
    copy = SDL_BeginGPUCopyPass(cmd);
    SDL_zero(src);
    src.transfer_buffer = transfer;
    src.pixels_per_row = (Uint32)one->backdrop_w;
    src.rows_per_layer = (Uint32)one->backdrop_h;
    SDL_zero(dst);
    dst.texture = backdrop_texture;
    dst.w = (Uint32)one->backdrop_w;
    dst.h = (Uint32)one->backdrop_h;
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return backdrop_texture;
}

/* Makes sure the one-screen picture's texture exists, (C x N) by (192 x N). */
static int ensure_picture(int columns, int scale)
{
    if (picture != NULL && picture_w == columns * scale && picture_h == KHDAYS_FRAME_H * scale) {
        return 1;
    }
    if (picture_wrapped != NULL) {
        SDL_DestroyTexture(picture_wrapped);
        picture_wrapped = NULL;
        picture_for = NULL;
    }
    if (picture != NULL) {
        SDL_ReleaseGPUTexture(device, picture);
    }
    picture = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                           SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, columns * scale,
                           KHDAYS_FRAME_H * scale);
    picture_w = picture != NULL ? columns * scale : 0;
    picture_h = picture != NULL ? KHDAYS_FRAME_H * scale : 0;
    picture_columns = picture != NULL ? columns : 0;
    return picture != NULL;
}

/* Makes sure a buffer holds at least `need` bytes (doubling; its contents are not kept). */
static int ensure_buffer(SDL_GPUBuffer **buffer, uint32_t *bytes, uint32_t need)
{
    if (need <= *bytes) {
        return 1;
    }
    *bytes = SDL_max(*bytes, 4096u);
    while (*bytes < need) {
        *bytes *= 2;
    }
    SDL_ReleaseGPUBuffer(device, *buffer);
    *buffer = make_buffer(*bytes);
    return *buffer != NULL;
}

/* The engine on screen `s` of package `p` (0 the upper). */
static int engine_on(const KhdaysFramePackage *p, int s)
{
    return s == 0 ? p->upper : !p->upper;
}

/* The Moogle Shop's screen variant `v` of description `from` (as onescreen.c's shop_desc makes the CPU's, but in 8
 * bits for the HD tiles): not wider, no master brightness unless `fade` (the normal one), no 3D unless `with3d`
 * (the normal one: its 3D at 1x, in 6 bits, so the screen in them too); slid back `slide` dots (its layers'
 * scroll less, its sprites more: the Panels page's); the cut ones without the layers of `without`, no blending,
 * over a black or a white backdrop. */
static void shop_description(const uint32_t *from, uint32_t *to, int v, int fade, unsigned without, int with3d,
                             int slide)
{
    const int keep3d = with3d && v == KHDAYS_SHOP_NORMAL;
    memcpy(to, from, KHDAYS_DESC_WORDS * 4u);
    to[KD_FLAGS] &= ~(uint32_t)KDF_SPLIT;
    if (!keep3d || !(to[KD_FLAGS] & KDF_BG0_IS_3D)) {
        to[KD_FLAGS] |= KDF_FINE;
    }
    to[KD_WIDE] = 0;
    if (v != KHDAYS_SHOP_NORMAL || !fade) {
        to[KD_MASTER] = 0;
    }
    if (v != KHDAYS_SHOP_NORMAL) {
        to[KD_BLEND] = 0;
        to[KD_BACKDROP] = v == KHDAYS_SHOP_CUT_WHITE ? 0x7fffu : 0u;
    }
    for (int l = 0; l < 4; ++l) {
        uint32_t *kind = &to[KD_LAYERS + l * KD_LAYER_WORDS + KDL_KIND];
        if (((*kind & 0xffu) == KDK_3D && !keep3d) || (v != KHDAYS_SHOP_NORMAL && (without & (1u << l)))) {
            *kind = (*kind & ~0xffu) | KDK_NONE;
        }
        if (slide != 0) {
            uint32_t *h = &to[KD_LAYERS + l * KD_LAYER_WORDS + KDL_HOFS];
            *h = (uint32_t)((int)*h - slide) & 511u;
        }
    }
    for (int s = 0; slide != 0 && s < 128; ++s) {
        uint32_t *x = &to[KD_SPRITES + s * KD_SPRITE_WORDS + KDS_X];
        *x = (uint32_t)((int32_t)*x + slide);
    }
}

/* The descriptions' buffers and the textures for the shop's screens wanted (`count` of them, screen and variant),
 * `scale` texels a DS dot; 0 when they cannot be made (the page then shows the CPU's). */
static int ensure_shop(const KhdaysFramePackage *p, int count, const int *screens, const int *variants, int scale)
{
    if (scale != shop_scale) {
        drop_shop_screens();
        shop_scale = scale;
    }
    for (int i = 0; i < count; ++i) {
        const int s = screens[i], v = variants[i];
        const uint32_t need = DESC_BYTES + element_bytes(p, engine_on(p, s));
        if (need > shop_desc_bytes[s][v]) {
            uint32_t bytes = shop_desc_bytes[s][v] != 0 ? shop_desc_bytes[s][v] : DESC_BYTES;
            while (bytes < need) {
                bytes *= 2;
            }
            if (shop_desc[s][v] != NULL) {
                SDL_ReleaseGPUBuffer(device, shop_desc[s][v]);
            }
            shop_desc[s][v] = make_buffer(bytes);
            shop_desc_bytes[s][v] = shop_desc[s][v] != NULL ? bytes : 0;
        }
        if (shop_screen[s][v] == NULL) {
            shop_screen[s][v] = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                             SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE,
                                             KHDAYS_FRAME_W * scale, KHDAYS_FRAME_H * scale);
        }
        if (shop_desc[s][v] == NULL || shop_screen[s][v] == NULL) {
            return 0;
        }
    }
    return 1;
}

static void drop_capture_copy(CaptureCopy *k)
{
    if (k->wrapped != NULL)
        SDL_DestroyTexture(k->wrapped);
    if (k->texture != NULL)
        SDL_ReleaseGPUTexture(device, k->texture);
    SDL_zerop(k);
}

/* The copy engine B's screen shows instead of engine B's picture, or NULL: engine A's picture of when it was on
 * that screen (the one it is not on in the package drawn last), while the capture is in use. */
#define STILL_NS ((Uint64)KHDAYS_KEPT_VBLANKS_BOTH * 16715u * 1000u) /* (a VBlank is 16.715 ms) */
static CaptureCopy *capture_copy_shown(void)
{
    CaptureCopy *k = &capture_copy[drawn_upper == 0 ? 1 : 0];
    if (!drawn_any || !drawn_capture || !k->ok || k->texture == NULL) {
        return NULL;
    }
    if (k->still) {
        /* a change of scene's still: for the 8 VBlanks the game keeps engine A away, by the clock (its picture
         * may be of long before, and no package may follow: the game sends none while nothing changes) */
        return drawn_both && SDL_GetTicksNS() - k->made_ns < STILL_NS ? k : NULL;
    }
    if (!khdays_two_screens_kept_shows(drawn_frame, k->frame, drawn_before, drawn_both, drawn_armed)) {
        return NULL;
    }
    return k;
}

/* When a new package comes (not the same one drawn again between two
 * pictures): keep engine A's picture of the previous one, if it was captured
 * (see above). */
static void hold_capture(const KhdaysFramePackage *p, int one)
{
    if (drawn_any && p->frame == drawn_frame) {
        return;
    }
    /* (also when engine A leaves a screen with no capture in use before: the change of scene's still,
     * two_screens.h KHDAYS_KEPT_VBLANKS_BOTH) */
    if (drawn_any && (drawn_capture || (p->upper != drawn_upper && drawn_whole)) && screen[0] != NULL) {
        /* as it was shown: shrunk to the size shown */
        SDL_GPUTexture *const as_shown = screens_shrunk[0] ? shrunk_screen[0].texture : screen[0];
        const int w = screens_shrunk[0] ? shrunk_screen[0].w : screen_columns[0] * screen_scale[0];
        const int h = screens_shrunk[0] ? shrunk_screen[0].h : KHDAYS_FRAME_H * screen_scale[0];
        CaptureCopy *k = &capture_copy[drawn_upper == 0 ? 0 : 1];
        k->ok = 0;
        if (k->texture == NULL || k->w != w || k->h != h) {
            drop_capture_copy(k);
            k->texture = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                      SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE, w, h);
            k->w = k->texture != NULL ? w : 0;
            k->h = k->texture != NULL ? h : 0;
        }
        if (k->texture != NULL) {
            SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device);
            if (cmd != NULL) {
                copy_texture(cmd, as_shown, k->texture, w, h); /* (a screen just composed: see copy_texture) */
                k->ok = SDL_SubmitGPUCommandBuffer(cmd);
                k->columns = screen_columns[0];
                k->frame = drawn_frame;
                k->still = !drawn_capture;
                k->made_ns = SDL_GetTicksNS();
            }
        }
    }
    drawn_before = drawn_any ? drawn_frame : p->frame;
    drawn_frame = p->frame;
    drawn_capture = p->capture;
    /* the game changing screens VBlank by VBlank (the 3D on both screens): the other screen's copy may be a few
     * VBlanks old. Not only at the VBlanks it arms a capture: when the game takes two VBlanks over a frame, engine
     * A stays on its screen for the second with no capture armed, and that package (one in every three to six at
     * the start of the Coliseum's scene on the Thor) showed the other screen as engine B's own picture, the DS's
     * capture. The game says it changes screens for 8 VBlanks after the last change (frame_package.h `both`);
     * the copy is too old after KHDAYS_KEPT_VBLANKS, so engine B's screen is its own again soon after it stops. */
    drawn_both = p->both != 0;
    drawn_armed = khdays_two_screens_armed_seen(&armed_seen, p->frame, p->dispcapcnt != 0u);
    drawn_upper = p->upper;
    drawn_whole = !one; /* (the one-screen picture composes only the parts of a screen it reads) */
    drawn_serial = p->list3d_serial;
    drawn_any = 1;
    if (trace_capture() && (drawn_capture || drawn_both)) {
        const CaptureCopy *shown_copy = capture_copy_shown();
        fprintf(stderr, "capture: frame %u, engine A on the %s screen%s%s; the other screen shows ", p->frame,
                drawn_upper == 0 ? "upper" : "lower", p->both ? " (the 3D on both)" : "",
                p->dispcapcnt != 0u ? ", a capture armed" : "");
        if (shown_copy != NULL) {
            fprintf(stderr, "the copy of frame %u\n", shown_copy->frame);
        } else {
            fprintf(stderr, "engine B's own picture\n");
        }
        fprintf(stderr, "capture: frame %u, list %u of %d polygons (%d flushes), engine A's flags %08x, B's %08x\n",
                p->frame, (unsigned)p->list3d_serial, (int)p->list3d.npolys, (int)p->list3d.flushes,
                (unsigned)p->desc2d[0][KD_FLAGS], (unsigned)p->desc2d[1][KD_FLAGS]);
    }
}

void khdays_gfx_render_forget_kept(void)
{
    capture_copy[0].ok = capture_copy[1].ok = 0;
    drawn_any = 0;
}

Uint64 khdays_gfx_render_still_ends(void)
{
    const CaptureCopy *k = capture_copy_shown();
    return k != NULL && k->still ? k->made_ns + STILL_NS : 0u;
}

int khdays_gfx_render_waits(const KhdaysFramePackage *p, unsigned now)
{
    return drawn_any && p->frame != drawn_frame && (p->wants & KHDAYS_WANT_3D) != 0u &&
           p->list3d_serial != drawn_serial && !khdays_gfx_render_capture_frame(p) &&
           khdays_two_screens_waits(&armed_seen, now, p->both != 0, p->dispcapcnt != 0u);
}

/* The screens composed whole on one screen too: KHDAYS_GFX=check reads them back whole (gpu_present.c
 * port2d_compare), and KHDAYS_GPU_SKIP=full2d measures what the parts spare. */
static int partial_2d = 1, keep_2d = 1; /* [video] partial_2d, keep_screens */

void khdays_gfx_render_set_savings(int partial, int keep)
{
    partial_2d = partial != 0;
    keep_2d = keep != 0;
}

static int reference; /* khdays_gfx_render_set_reference */

void khdays_gfx_render_set_reference(int on)
{
    reference = on != 0;
}

static int checked_whole(void)
{
    const char *gfx = SDL_getenv("KHDAYS_GFX");
    return (gfx != NULL && SDL_strcmp(gfx, "check") == 0) || gpu_skip("full2d");
}

/* ... or as the settings say (partial_2d off): then they are still composed coarse and kept. */
static int whole_screens(void)
{
    return checked_whole() || !partial_2d || reference;
}

/* The parts of each engine's screen the one-screen picture reads, in DS dots: x0, y0, x1, y1 (x1, y1 past the
 * last). The source rectangles of the shapes that take from a screen (onescreen.h ko_pixel), a dot wider each side
 * for the sampling's rounding, mark the screen's 8 x 8 tiles they touch; each row's runs of marked tiles, joined
 * to the part above when it spans the same columns, are the parts. On the tiles' grid the parts never overlap and
 * are whole dispatch groups (8 x 8 DS pixels in the pre pass, 8 x 8 output pixels in the composition), so no two
 * threads write one texel: Vulkan counts that a race even with the same value. The rest of the screen is not
 * composed: on a one-screen picture that borrows two corners of the lower screen, that was most of its cost
 * (the Tab A9+'s field: 25 ms of a 70 ms frame). */
#define ONE_TILE 8
#define ONE_TILES_X (PRE_COLUMNS / ONE_TILE)
#define ONE_TILES_Y (KHDAYS_FRAME_H / ONE_TILE)
typedef struct OneReads {
    int count[2]; /* -1: the screen composed whole (a shape's numbers not usable, or too many parts) */
    int rect[2][ONE_READS][4];
} OneReads;

static int finite_dots(float v)
{
    return SDL_isinff(v) == 0 && SDL_isnanf(v) == 0;
}

/* v clamped to 0..hi, as a float: before it becomes an integer */
static float clamp_dots(float v, float hi)
{
    return v < 0.0f ? 0.0f : v > hi ? hi : v;
}

static void one_reads(const KhdaysOneScreenDraw *one, int upper, const int columns[2], OneReads *out)
{
    static unsigned char marked[2][ONE_TILES_Y][ONE_TILES_X];
    int tiles_x[2];
    SDL_zerop(out);
    SDL_zeroa(marked);
    for (int e = 0; e < 2; ++e) {
        tiles_x[e] = SDL_min((columns[e] + ONE_TILE - 1) / ONE_TILE, ONE_TILES_X);
        if (columns[e] > PRE_COLUMNS || columns[e] <= 0) {
            out->count[e] = -1;
        }
    }
    for (int i = 0; i < one->shape_count; ++i) {
        const uint32_t *w = one->shapes + (size_t)i * KO_WORDS;
        float sx, sy, sw, sh, x1, y1, x2, y2, gx, gy;
        int e;
        if ((w[KO_FLAGS] & (KOF_3D | KOF_IMAGE)) != 0u) {
            continue; /* the 3D, or an image of its own: no screen read */
        }
        memcpy(&sx, &w[KO_SRC_X], 4);
        memcpy(&sy, &w[KO_SRC_Y], 4);
        memcpy(&sw, &w[KO_SRC_W], 4);
        memcpy(&sh, &w[KO_SRC_H], 4);
        memcpy(&x1, &w[KO_DST_X1], 4);
        memcpy(&y1, &w[KO_DST_Y1], 4);
        memcpy(&x2, &w[KO_DST_X2], 4);
        memcpy(&y2, &w[KO_DST_Y2], 4);
        memcpy(&gx, &w[KO_SCALE_X], 4);
        memcpy(&gy, &w[KO_SCALE_Y], 4);
        e = (w[KO_FLAGS] & KOF_LOWER) != 0u ? !upper : upper;
        /* a repeated shape wraps at its destination's length in source dots, which may pass its rectangle; turned
         * over (mirror), the part past it lies before its start: both sides taken */
        if (gx > 0.0f && (x2 - x1) / gx > sw) {
            const float more = (x2 - x1) / gx - sw;
            sx -= more;
            sw += 2.0f * more;
        }
        if (gy > 0.0f && (y2 - y1) / gy > sh) {
            const float more = (y2 - y1) / gy - sh;
            sy -= more;
            sh += 2.0f * more;
        }
        if (!finite_dots(sx) || !finite_dots(sy) || !finite_dots(sx + sw) || !finite_dots(sy + sh) || sw < 0.0f ||
            sh < 0.0f) {
            out->count[e] = -1; /* numbers that say no place: the whole screen */
            continue;
        }
        {
            /* source_at clamps to the screen: a rectangle past its edge reads the edge */
            const float wide = (float)columns[e] - 1.0f, high = (float)KHDAYS_FRAME_H - 1.0f;
            const int c0 = (int)clamp_dots(SDL_floorf(sx) - 1.0f, wide) / ONE_TILE;
            const int r0 = (int)clamp_dots(SDL_floorf(sy) - 1.0f, high) / ONE_TILE;
            const int c1 = (int)clamp_dots(SDL_ceilf(sx + sw) + 1.0f, wide) / ONE_TILE;
            const int r1 = (int)clamp_dots(SDL_ceilf(sy + sh) + 1.0f, high) / ONE_TILE;
            for (int ty = r0; ty <= r1 && ty < ONE_TILES_Y; ++ty) {
                for (int tx = c0; tx <= c1 && tx < tiles_x[e]; ++tx) {
                    marked[e][ty][tx] = 1;
                }
            }
        }
    }
    for (int e = 0; e < 2; ++e) {
        for (int ty = 0; ty < ONE_TILES_Y && out->count[e] >= 0; ++ty) {
            int tx = 0;
            while (tx < tiles_x[e] && out->count[e] >= 0) {
                int end = tx, joined = 0;
                if (!marked[e][ty][tx]) {
                    ++tx;
                    continue;
                }
                while (end < tiles_x[e] && marked[e][ty][end]) {
                    ++end;
                }
                for (int k = 0; k < out->count[e] && !joined; ++k) {
                    int *r = out->rect[e][k];
                    if (r[3] == ty * ONE_TILE && r[0] == tx * ONE_TILE && r[2] == end * ONE_TILE) {
                        r[3] += ONE_TILE; /* the part above, as wide, ends where this run starts: grown down */
                        joined = 1;
                    }
                }
                if (!joined && out->count[e] == ONE_READS) {
                    out->count[e] = -1; /* too many: the whole screen */
                } else if (!joined) {
                    int *r = out->rect[e][out->count[e]++];
                    r[0] = tx * ONE_TILE;
                    r[1] = ty * ONE_TILE;
                    r[2] = end * ONE_TILE;
                    r[3] = (ty + 1) * ONE_TILE;
                }
                tx = end;
            }
        }
    }
}

/* A weaker card composes the one-screen picture's sources a DS pixel at a time (draw). */
static int coarse_2d = -1; /* KHDAYS_COARSE_2D=1 or 0 says it instead, to try it on any card */
static int coarse_pictures[2]; /* KHDAYS_PERF: the pictures each engine's screen was composed so, since it last said */
static unsigned composed_total, coarse_total; /* every screen composed, and those composed so (the session log's speed) */

void khdays_gfx_render_coarse_counts(unsigned *composed, unsigned *coarse)
{
    *composed = composed_total;
    *coarse = coarse_total;
}

void khdays_gfx_render_set_coarse_2d(int on)
{
    const char *asked = SDL_getenv("KHDAYS_COARSE_2D");
    coarse_2d = asked != NULL ? SDL_atoi(asked) != 0 : on != 0;
}

/* Whether the 2D is composed once a DS dot (spread2d.hlsl): on, but for KHDAYS_2D_SPARSE=0. */
static int sparse_now(void)
{
    if (sparse_2d < 0) {
        const char *asked = SDL_getenv("KHDAYS_2D_SPARSE");
        sparse_2d = asked == NULL ? 1 : SDL_atoi(asked) == 2 ? 2 : SDL_atoi(asked) != 0; /* 2: at 2x too, to measure */
        fprintf(stderr, "host: the 2D a DS dot at a time (KHDAYS_2D_SPARSE): %s%s\n", sparse_2d ? "on" : "off",
                sparse_2d && !pre_shared ? ", but the card can't read and write its verdicts in one pass: off" : "");
    }
    return sparse_2d && pre_shared && spread_pipeline != NULL && spread_groups[0] != NULL && spread_groups[1] != NULL;
}

/* KHDAYS_PERF: how many dots spread2d.hlsl listed for engine e's screen, and why (SPREAD_WHY_*), read back from
 * the card (the frame's work so far submitted and waited for: every 300 pictures only). */
static int spread_report(int e, SDL_GPUCommandBuffer **cmd)
{
    static const char *const why[SPREAD_WHYS] = {"a replacement's or element's texel", "the 3D read", "only the 3D there",
                                                 "the 3D alone allowed", "split", "backdrop a second target",
                                                 "wide"};
    SDL_GPUTransferBufferCreateInfo info;
    SDL_GPUTransferBuffer *download;
    SDL_GPUCopyPass *copy;
    SDL_GPUFence *fence;
    SDL_zero(info);
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = 1024;
    download = SDL_CreateGPUTransferBuffer(device, &info);
    if (download == NULL) {
        return 1; /* (no report this time; the frame goes on) */
    }
    copy = SDL_BeginGPUCopyPass(*cmd);
    for (int k = 0; k < 2; ++k) {
        SDL_GPUTextureRegion region;
        SDL_GPUTextureTransferInfo to;
        SDL_zero(region);
        region.texture = pre2d[e];
        region.x = k == 0 ? 0u : SPREAD_STATS_X;
        region.y = k == 0 ? SPREAD_LIST_ROW : SPREAD_STATS_ROW;
        region.w = k == 0 ? 1u : 8u;
        region.h = 1;
        region.d = 1;
        SDL_zero(to);
        to.transfer_buffer = download;
        to.offset = (Uint32)k * 512u;
        to.pixels_per_row = 64; /* rows 256 bytes apart, as Direct3D 12 places them */
        to.rows_per_layer = 1;
        SDL_DownloadFromGPUTexture(copy, &region, &to);
    }
    {
        /* the list's dispatch's groups as the card holds them (x, y, z) */
        SDL_GPUBufferRegion from;
        SDL_GPUTransferBufferLocation to;
        SDL_zero(from);
        from.buffer = spread_groups[e];
        from.size = 12;
        SDL_zero(to);
        to.transfer_buffer = download;
        to.offset = 768;
        SDL_DownloadFromGPUBuffer(copy, &from, &to);
    }
    SDL_EndGPUCopyPass(copy);
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(*cmd);
    *cmd = SDL_AcquireGPUCommandBuffer(device);
    if (fence == NULL || *cmd == NULL) {
        /* the frame's work so far not submitted, or no command buffer for the rest: the frame fails */
        if (fence != NULL) {
            SDL_ReleaseGPUFence(device, fence);
        }
        SDL_ReleaseGPUTransferBuffer(device, download);
        return 0;
    }
    if (SDL_WaitForGPUFences(device, true, &fence, 1)) {
        const uint32_t *w = (const uint32_t *)SDL_MapGPUTransferBuffer(device, download, false);
        if (w != NULL) {
            char line[512];
            int at = SDL_snprintf(line, sizeof(line), "host: engine %c listed %u dots to compose at each texel (",
                                  e == 0 ? 'A' : 'B', (unsigned)w[0]);
            for (unsigned b = 0; b < SPREAD_WHYS && at > 0 && at < (int)sizeof(line); ++b) {
                at += SDL_snprintf(line + at, sizeof(line) - (size_t)at, "%s%s %u", b ? ", " : "", why[b],
                                   (unsigned)w[128 + b]);
            }
            fprintf(stderr, "%s); the list's dispatch %u x %u x %u groups\n", line, (unsigned)w[192], (unsigned)w[193],
                    (unsigned)w[194]);
            SDL_UnmapGPUTransferBuffer(device, download);
        }
    }
    SDL_ReleaseGPUFence(device, fence);
    SDL_ReleaseGPUTransferBuffer(device, download);
    return 1;
}

static int coarse_now(void)
{
    if (coarse_2d < 0) {
        khdays_gfx_render_set_coarse_2d(0); /* not said: off, but for KHDAYS_COARSE_2D */
    }
    return coarse_2d;
}

/* Whether the frame's 2D has tiles a mod draws instead (runtime/mods/tiles2d.h): graphics finer than the DS's. */
static int finer_than_ds(const KhdaysFramePackage *p)
{
    for (size_t i = 0; i < SDL_arraysize(p->hd2d); ++i) {
        if (p->hd2d[i] != 0u) {
            return 1;
        }
    }
    return 0;
}

/* The one-screen picture's texels in two sets of parts (x0, y0, x1, y1, texels): those a shape can reach, and
 * the rest, which are the 3D or the backdrop alone and need no shape looked at -- most of a field's picture.
 * On the picture's 8 x 8 tiles (whole dispatch groups), each tile in one set, as one_reads' parts. The first
 * set's parts each with the shapes reaching them (onescreen.hlsl reach_low: each shape looked at costs a texel
 * its words, read one by one), or with every shape when those parts are too many.
 * A shape doesn't reach a tile where all it would read of engine A's 2D is empty (`empty_2d`): most of the boxes
 * the field's commands, portrait and map are cut out with. */
static struct {
    int ok; /* the screen engine A has now was told apart by tile (sort_parts) */
    uint8_t tile[ONE_TILES_Y][KHDAYS_FRAME_W / ONE_TILE]; /* 1: nothing but the 3D shows in it */
} empty_2d;

/* Whether the shape of words w reads nothing but empty tiles for the picture's texels x0..x1, y0..y1 (past the last).
 * Its source there, a texel and a dot wider each side (ko_pixel's footprint and the rounding), held to its rectangle
 * as ko_pixel holds it. */
static int reads_empty(const uint32_t *w, int scale, int x0, int y0, int x1, int y1)
{
    const float texel = 1.0f / (float)scale;
    float f[KO_WORDS], lo[2], hi[2];
    memcpy(f, w, sizeof(f));
    for (int axis = 0; axis < 2; ++axis) {
        const float from = f[KO_SRC_X + axis], size = f[KO_SRC_W + axis], at = f[KO_DST_X1 + axis];
        const float by = f[KO_SCALE_X + axis], last = axis == 0 ? KHDAYS_FRAME_W - 1.0f : KHDAYS_FRAME_H - 1.0f;
        float a, b;
        if (!(by > 0.0f) || !(size > 0.0f) || !finite_dots(by) || !finite_dots(from) || !finite_dots(size)) {
            return 0;
        }
        a = ((float)(axis == 0 ? x0 : y0) * texel - texel - at) / by - 1.0f;
        b = ((float)(axis == 0 ? x1 : y1) * texel + texel - at) / by + 1.0f;
        if ((w[KO_FLAGS] & (axis == 0 ? KOF_MIRROR_X : KOF_MIRROR_Y)) != 0u) {
            const float turned = size - a;
            a = size - b;
            b = turned;
        }
        if (by < 1.0f) { /* (one enlarged takes the texel where it falls) */
            a = clamp_dots(a, size);
            b = clamp_dots(b, size);
        }
        lo[axis] = clamp_dots(from + a - 1.0f, last);
        hi[axis] = clamp_dots(from + b + 1.0f, last);
    }
    for (int ty = (int)lo[1] / ONE_TILE; ty <= (int)hi[1] / ONE_TILE; ++ty) {
        for (int tx = (int)lo[0] / ONE_TILE; tx <= (int)hi[0] / ONE_TILE; ++tx) {
            if (!empty_2d.tile[ty][tx]) {
                return 0;
            }
        }
    }
    return 1;
}

#define COVER_TILES_X 512
#define COVER_TILES_Y 160
#define COVER_PARTS 96
typedef struct OneCovers {
    int count[2]; /* [0] the texels a shape can reach, [1] the rest; -1: the picture in one piece */
    int rect[2][COVER_PARTS][4];
    uint64_t reach[2][COVER_PARTS]; /* a bit a shape; the 64th and after all in the last */
} OneCovers;

/* The runs of tiles with the same shapes joined into parts; 0 when they are too many. */
static int cover_parts(uint64_t (*marked)[COVER_TILES_X], int tiles_x, int tiles_y, OneCovers *out)
{
    SDL_zerop(out);
    for (int ty = 0; ty < tiles_y; ++ty) {
        int tx = 0;
        while (tx < tiles_x) {
            const uint64_t reach = marked[ty][tx];
            const int set = reach != 0 ? 0 : 1;
            int end = tx, joined = 0;
            while (end < tiles_x && marked[ty][end] == reach) {
                ++end;
            }
            for (int k = 0; k < out->count[set] && !joined; ++k) {
                int *r = out->rect[set][k];
                if (r[3] == ty * 8 && r[0] == tx * 8 && r[2] == end * 8 && out->reach[set][k] == reach) {
                    r[3] += 8; /* the part above, as wide, ends where this run starts: grown down */
                    joined = 1;
                }
            }
            if (!joined && out->count[set] == COVER_PARTS) {
                return 0;
            }
            if (!joined) {
                int *r = out->rect[set][out->count[set]];
                out->reach[set][out->count[set]++] = reach;
                r[0] = tx * 8;
                r[1] = ty * 8;
                r[2] = end * 8;
                r[3] = (ty + 1) * 8;
            }
            tx = end;
        }
    }
    return 1;
}

/* `empty`: the shapes may be left out where engine A's 2D is empty; `upper`: the engine of the upper screen. */
static void one_covers(const KhdaysOneScreenDraw *one, int scale, int width, int height, int upper, int empty,
                       OneCovers *out)
{
    static uint64_t marked[COVER_TILES_Y][COVER_TILES_X];
    const int tiles_x = (width + 7) / 8, tiles_y = (height + 7) / 8;
    SDL_zerop(out);
    if (tiles_x > COVER_TILES_X || tiles_y > COVER_TILES_Y || tiles_x <= 0 || tiles_y <= 0) {
        out->count[0] = out->count[1] = -1;
        return;
    }
    for (int ty = 0; ty < tiles_y; ++ty) {
        memset(marked[ty], 0, (size_t)tiles_x * sizeof(marked[ty][0]));
    }
    for (int i = 0; i < one->shape_count; ++i) {
        const uint32_t *w = one->shapes + (size_t)i * KO_WORDS;
        float x1, y1, x2, y2;
        int c0 = 0, c1 = tiles_x - 1, r0 = 0, r1 = tiles_y - 1;
        /* (a forced shape shows its empty texels too; a repeated one's source is not followed) */
        const int may_be_empty =
            empty && ((w[KO_FLAGS] & KOF_LOWER) != 0u ? !upper : upper) == 0 &&
            (w[KO_FLAGS] & (KOF_3D | KOF_IMAGE | KOF_FORCE | KOF_REPEAT_X | KOF_REPEAT_Y)) == 0u;
        memcpy(&x1, &w[KO_DST_X1], 4);
        memcpy(&y1, &w[KO_DST_Y1], 4);
        memcpy(&x2, &w[KO_DST_X2], 4);
        memcpy(&y2, &w[KO_DST_Y2], 4);
        if (!finite_dots(x1) || !finite_dots(y1) || !finite_dots(x2) || !finite_dots(y2)) {
            out->count[0] = out->count[1] = -1; /* numbers that say no place */
            return;
        }
        /* ko_pixel takes the texel whose middle, in DS dots, is within x1..x2 and y1..y2 (a repeated shape:
         * every column, or every row); a texel more each side for the rounding */
        if ((w[KO_FLAGS] & KOF_REPEAT_X) == 0u) {
            c0 = (int)clamp_dots(SDL_floorf(SDL_min(x1, x2) * (float)scale) - 1.0f, (float)(width - 1)) / 8;
            c1 = (int)clamp_dots(SDL_ceilf(SDL_max(x1, x2) * (float)scale) + 1.0f, (float)(width - 1)) / 8;
        }
        if ((w[KO_FLAGS] & KOF_REPEAT_Y) == 0u) {
            r0 = (int)clamp_dots(SDL_floorf(SDL_min(y1, y2) * (float)scale) - 1.0f, (float)(height - 1)) / 8;
            r1 = (int)clamp_dots(SDL_ceilf(SDL_max(y1, y2) * (float)scale) + 1.0f, (float)(height - 1)) / 8;
        }
        for (int ty = r0; ty <= r1; ++ty) {
            for (int tx = c0; tx <= c1; ++tx) {
                if (may_be_empty && reads_empty(w, scale, tx * 8, ty * 8, tx * 8 + 8, ty * 8 + 8)) {
                    continue;
                }
                marked[ty][tx] |= (uint64_t)1 << (i < 63 ? i : 63);
            }
        }
    }
    if (cover_parts(marked, tiles_x, tiles_y, out)) {
        return;
    }
    for (int ty = 0; ty < tiles_y; ++ty) {
        for (int tx = 0; tx < tiles_x; ++tx) {
            marked[ty][tx] = marked[ty][tx] != 0 ? ~(uint64_t)0 : 0;
        }
    }
    if (!cover_parts(marked, tiles_x, tiles_y, out)) {
        out->count[0] = out->count[1] = -1; /* too many: in one piece */
    }
}

/* A screen composed a DS pixel at a time (coarse_now), but where an element is drawn finer than the DS's pixels
 * or between them (the port's own text): the parts' 8 x 8 tiles such an element touches are composed at each
 * output pixel, as without it, and the rest a DS pixel at a time. The parts in two sets (x0, y0, x1, y1, DS
 * dots), each tile in one; -1 when they are too many, and the screen is then composed at each output pixel. */
#define FINE_PARTS 96
typedef struct FineParts {
    int count[2]; /* [0] a DS pixel at a time, [1] each output pixel */
    int rect[2][FINE_PARTS][4];
} FineParts;

static void fine_parts(const KhdaysFramePackage *p, int e, int split, int (*parts)[4], int part_count, int columns,
                       FineParts *out)
{
    static unsigned char marked[ONE_TILES_Y][ONE_TILES_X];
    const int tiles_x = (columns + ONE_TILE - 1) / ONE_TILE;
    SDL_zerop(out);
    if (tiles_x > ONE_TILES_X || tiles_x <= 0) {
        out->count[0] = out->count[1] = -1;
        return;
    }
    memset(marked, 0, sizeof(marked));
    for (uint32_t i = 0; i < p->elements[e].count; ++i) {
        const uint32_t *w = p->elements[e].records + (size_t)i * KE_WORDS;
        float x, y, ew, eh;
        int c0, c1, r0, r1;
        memcpy(&x, &w[KE_X], 4);
        memcpy(&y, &w[KE_Y], 4);
        memcpy(&ew, &w[KE_W], 4);
        memcpy(&eh, &w[KE_H], 4);
        if (w[KE_IW] == 0u || w[KE_IH] == 0u || (split && (w[KE_SLOT] & KES_PICTURE) != 0u) ||
            (w[KE_SLOT] & KES_OVERLAY) != 0u) {
            continue; /* not drawn here (compose.h kd_element_texel) */
        }
        if (!finite_dots(x) || !finite_dots(y) || !finite_dots(ew) || !finite_dots(eh)) {
            out->count[0] = out->count[1] = -1; /* numbers that say no place */
            return;
        }
        if ((float)w[KE_IW] == ew && (float)w[KE_IH] == eh && x == SDL_floorf(x) && y == SDL_floorf(y)) {
            continue; /* a texel a DS pixel, on the DS's pixels: the same all over each */
        }
        if ((w[KE_SLOT] & KES_BLOCKY) != 0u && x == SDL_floorf(x) && y == SDL_floorf(y) && ew >= 1.0f && eh >= 1.0f &&
            ew == SDL_floorf(ew) && eh == SDL_floorf(eh) && w[KE_IW] % (uint32_t)ew == 0u &&
            w[KE_IH] % (uint32_t)eh == 0u && w[KE_IW] / (uint32_t)ew == w[KE_IH] / (uint32_t)eh) {
            /* DS pixels made square blocks, drawn at the size they were made for (KES_BLOCKY) and on the DS's
             * pixels: each DS pixel falls on one block (the Tab A9+'s command deck, 176 x 112 texels drawn 88 x 56:
             * its tiles composed at each output pixel cost the Mission Mode tutorial's field 3.5 ms of engine A's
             * 11.7, 2026-11-27) */
            continue;
        }
        if (x + ew <= 0.0f || y + eh <= 0.0f || x >= (float)columns || y >= (float)KHDAYS_FRAME_H) {
            continue;
        }
        c0 = (int)clamp_dots(SDL_floorf(x), (float)(columns - 1)) / ONE_TILE;
        c1 = (int)clamp_dots(SDL_ceilf(x + ew), (float)(columns - 1)) / ONE_TILE;
        r0 = (int)clamp_dots(SDL_floorf(y), (float)(KHDAYS_FRAME_H - 1)) / ONE_TILE;
        r1 = (int)clamp_dots(SDL_ceilf(y + eh), (float)(KHDAYS_FRAME_H - 1)) / ONE_TILE;
        if (c1 < c0 || r1 < r0) {
            continue; /* a negative width or height: no place (memset's length would wrap) */
        }
        for (int ty = r0; ty <= r1; ++ty) {
            memset(&marked[ty][c0], 1, (size_t)(c1 - c0 + 1));
        }
    }
    for (int k = 0; k < part_count; ++k) {
        /* each part's tiles by rows, a run of one set joined to the part above it when as wide */
        const int first[2] = {out->count[0], out->count[1]};
        for (int y0 = parts[k][1]; y0 < parts[k][3]; y0 += ONE_TILE) {
            const int y1 = SDL_min(y0 + ONE_TILE, parts[k][3]);
            int x0 = parts[k][0];
            while (x0 < parts[k][2]) {
                const int set = marked[SDL_min(y0 / ONE_TILE, ONE_TILES_Y - 1)][SDL_min(x0 / ONE_TILE, tiles_x - 1)];
                int x1 = x0, joined = 0;
                while (x1 < parts[k][2] &&
                       marked[SDL_min(y0 / ONE_TILE, ONE_TILES_Y - 1)][SDL_min(x1 / ONE_TILE, tiles_x - 1)] == set) {
                    x1 = SDL_min((x1 / ONE_TILE + 1) * ONE_TILE, parts[k][2]);
                }
                for (int j = first[set]; j < out->count[set] && !joined; ++j) {
                    int *r = out->rect[set][j];
                    if (r[3] == y0 && r[0] == x0 && r[2] == x1) {
                        r[3] = y1;
                        joined = 1;
                    }
                }
                if (!joined && out->count[set] == FINE_PARTS) {
                    out->count[0] = out->count[1] = -1;
                    return;
                } else if (!joined) {
                    int *r = out->rect[set][out->count[set]++];
                    r[0] = x0;
                    r[1] = y0;
                    r[2] = x1;
                    r[3] = y1;
                }
                x0 = x1;
            }
        }
    }
}

/* A screen kept from the picture before: an engine that reads no 3D gives the same screen when what the card
 * is sent for it (its description, palettes, elements and sprites: `sent`), its memory (a page of its areas
 * changed since: `stale`), the replacements' buffer, its parts and its composition's parameters are the same.
 * Its passes are then left out whole -- the screen's texture is not bound, so not made anew -- and what reads
 * it finds what the last composition left. A menu that stands still, the lower screen under a field, and the
 * pictures drawn between two game frames: on a Tab A9+ a screen's passes cost 4 to 7 ms of a 20 ms picture.
 * Compared whole, not by a hash: a screen wrongly kept would stay wrong. Not while measuring or checking
 * (KHDAYS_GPU_SKIP, KHDAYS_GPU_TIME, KHDAYS_GFX=check), and KHDAYS_KEEP_2D=0 composes every time. */
typedef struct KeptHow {
    Compose2dParams cp;
    int parts[ONE_READS][4];
    int part_count, how, coarse;
    uint32_t hd_changes;  /* the replacements' buffer */
    uint64_t hd_written;  /* the latest rewrite of a picture it reads */
    SDL_GPUComputePipeline *pipeline;
    SDL_GPUTexture *texture;
} KeptHow;

static struct {
    int ok, stale;
    uint8_t *sent;
    uint32_t sent_bytes, sent_room;
    KeptHow how;
} kept[2];
static int sent_changed[2]; /* what the card was sent for the engine differed from the picture before (cpu_screen) */

static void forget_kept(void)
{
    kept[0].ok = kept[1].ok = 0;
}

/* What the card is sent for engine e this picture: its screen is stale when that differs from the last. */
static void kept_sent(int e, const uint8_t *bytes, uint32_t n)
{
    if (kept[e].sent_bytes == n && kept[e].sent != NULL && memcmp(kept[e].sent, bytes, n) == 0) {
        return;
    }
    kept[e].stale = 1;
    sent_changed[e] = 1;
    if (n > kept[e].sent_room) {
        uint8_t *grown = (uint8_t *)SDL_realloc(kept[e].sent, n);
        if (grown == NULL) {
            kept[e].sent_bytes = 0; /* not kept: never the same */
            return;
        }
        kept[e].sent = grown;
        kept[e].sent_room = n;
    }
    if (kept[e].sent == NULL) {
        kept[e].sent_bytes = 0; /* (nothing sent, nothing to keep it by) */
        return;
    }
    memcpy(kept[e].sent, bytes, n);
    kept[e].sent_bytes = n;
}

/* The latest rewrite in place of a picture engine e's composition reads (khdays_gpu_hd_written_at): its elements'
 * images and the mods' tiles (all of them, both engines'). A picture the other engine alone draws -- the command
 * deck's, rewritten as it moves -- keeps this one's screen: on the Tab A9+ the lower screen of the Mission Mode
 * tutorial's field was composed again 50 pictures in 300 for it, 5 to 7 of its 42-46 pictures a second. */
static uint64_t hd_written_for(const KhdaysFramePackage *p, int e)
{
    uint64_t latest = 0u;
    for (uint32_t i = 0; i < p->elements[e].count; ++i) {
        const uint64_t w = khdays_gpu_hd_written_at(p->elements[e].records[(size_t)i * KE_WORDS + KE_IMAGE]);
        latest = w > latest ? w : latest;
    }
    if (finer_than_ds(p)) {
        for (size_t i = 0; i < SDL_arraysize(p->hd2d); ++i) {
            if (p->hd2d[i] != 0u) {
                const uint64_t w = khdays_gpu_hd_written_at((p->hd2d[i] >> 20) - 1u);
                latest = w > latest ? w : latest;
            }
        }
    }
    return latest;
}

static int kept_screen(const KhdaysFramePackage *p, int e, const Compose2dParams *cp, int (*parts)[4], int part_count,
                       int how)
{
    static int asked = -1, perf = -1, pictures[2], hits[2];
    KeptHow now;
    int hit;
    if (reference) {
        return 0; /* composed anew; what is kept is as good after it (the same screen, whole) */
    }
    if (asked < 0) {
        const char *keep = SDL_getenv("KHDAYS_KEEP_2D");
        asked = keep == NULL || SDL_atoi(keep) != 0;
        perf = SDL_getenv("KHDAYS_PERF") != NULL;
    }
    if (!asked || cp->source3d != 0u || part_count > ONE_READS || kept[e].sent_bytes == 0 || !keep_2d || checked_whole() ||
        SDL_getenv("KHDAYS_GPU_SKIP") != NULL || SDL_getenv("KHDAYS_GPU_TIME") != NULL) {
        kept[e].ok = 0;
        return 0;
    }
    SDL_zero(now); /* (its padding too: compared by its bytes) */
    now.cp = *cp;
    memcpy(now.parts, parts, sizeof(parts[0]) * (size_t)part_count);
    now.part_count = part_count;
    now.how = how;
    now.coarse = coarse_now();
    now.hd_changes = khdays_gpu_hd_changes();
    now.hd_written = hd_written_for(p, e);
    now.pipeline = compose_engine[e];
    now.texture = screen[e];
    hit = kept[e].ok && !kept[e].stale && memcmp(&kept[e].how, &now, sizeof(now)) == 0;
    hits[e] += hit;
    if (perf && ++pictures[e] == 300) {
        /* KHDAYS_PERF: how often each screen was kept */
        fprintf(stderr, "host: engine %c's screen kept %d times in 300%c", e == 0 ? 'A' : 'B', hits[e], 10);
        pictures[e] = hits[e] = 0;
    }
    if (hit) {
        return 1;
    }
    kept[e].ok = 1;
    kept[e].stale = 0;
    kept[e].how = now;
    return 0;
}

/* --- The 2D composed on the CPU (cpu_2d.h) ------------------------------------------------------ */

static int cpu_2d = -1; /* khdays_gfx_render_set_cpu_2d */
#define CPU_IMAGES_MOST 32 /* rewritten pictures held still at once */
static SDL_GPUComputePipeline *records_pipeline;
static SDL_GPUBuffer *cpu_records[2];
static uint32_t cpu_records_bytes[2];
static SDL_GPUTransferBuffer *cpu_upload[2];
static uint32_t cpu_upload_bytes[2];

/* records2d.hlsl's constant buffer, register for register. */
typedef struct Records2dParams {
    uint32_t dots_w, dots_h, from_x, from_y, columns, desc_flags, desc_blend, desc_coef;
    uint32_t desc_master, desc_backdrop, desc_hofs3d, desc_wide;
} Records2dParams;

void khdays_gfx_render_set_cpu_2d(int on)
{
    const char *asked = SDL_getenv("KHDAYS_CPU_2D");
    cpu_2d = asked != NULL ? SDL_atoi(asked) != 0 : on != 0;
}

/* The elements' pictures by their ids, as they show: set for those of the screen being composed (cpu_screen). */
static const uint32_t **cpu_images;
static uint32_t cpu_image_count;

static const uint32_t *cpu_texels(uint32_t image)
{
    return image < cpu_image_count ? cpu_images[image] : NULL;
}

/* Finds picture `id` for cpu_texels, `changed` another number when it changed; 0 when it is the card's alone. */
static int cpu_image(uint32_t id, uint32_t *changed)
{
    const KhdaysTextureReplacement *r;
    if (id >= cpu_image_count) {
        const uint32_t count = (uint32_t)khdays_textures_replacements();
        const uint32_t **grown =
            id < count ? (const uint32_t **)SDL_realloc((void *)cpu_images, sizeof(*cpu_images) * count) : NULL;
        if (grown == NULL) {
            return 0;
        }
        SDL_memset((void *)(grown + cpu_image_count), 0, sizeof(*cpu_images) * (count - cpu_image_count));
        cpu_images = grown;
        cpu_image_count = count;
    }
    if (khdays_sequence_gpu_drew(id)) {
        cpu_images[id] = khdays_sequence_gpu_texels(id, changed);
        *changed |= 0x80000000u;
    } else {
        r = khdays_textures_replacement((int)id);
        cpu_images[id] = r != NULL ? r->rgba : NULL;
        *changed = khdays_textures_version((int)id);
    }
    return cpu_images[id] != NULL;
}

static int cpu_buffers(int e, uint32_t bytes, int with_records)
{
    if (bytes > cpu_upload_bytes[e]) {
        SDL_GPUTransferBufferCreateInfo info;
        SDL_ReleaseGPUTransferBuffer(device, cpu_upload[e]);
        SDL_zero(info);
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = bytes + bytes / 2u;
        cpu_upload[e] = SDL_CreateGPUTransferBuffer(device, &info);
        cpu_upload_bytes[e] = cpu_upload[e] != NULL ? info.size : 0u;
    }
    return cpu_upload[e] != NULL && (!with_records || ensure_buffer(&cpu_records[e], &cpu_records_bytes[e], bytes));
}

/* Where nothing but the 3D shows (gfx/only3d.h), shaders/only3d.hlsl draws in the place of records2d.hlsl and
 * onescreen.hlsl: its constant buffer, register for register, and its pipeline (NULL: those draw everything). */
typedef struct Only3dParams {
    uint32_t origin_x, origin_y, end_x, end_y, offset_x, shrink, form, fine;
    uint32_t blends, under, master, unused;
} Only3dParams;

/* Whether the 3D's own texel is all there is to read at each of the picture's: no edge marking or fog to finish it
 * with, none of it drawn apart, whole texels of the picture to one of it, none of them mixed. */
static int only3d_reads(uint32_t disp3dcnt, uint32_t hud3d, uint32_t scale, uint32_t scale3d, uint32_t smooth)
{
    return only3d != NULL && !gpu_skip("only3d") && (disp3dcnt & 0xa0u) == 0u && hud3d == 0u && scale3d != 0u &&
           scale % scale3d == 0u && (scale == scale3d || smooth == 0u);
}

/* Draws the `count` parts (texels, from multiples of 8) into `to`, a new one when `cycle`; over the picture `behind`,
 * as large, or NULL: over op->under. */
static void draw_only3d(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *to, bool cycle, SDL_GPUTexture *color3d,
                        SDL_GPUTexture *behind, Only3dParams *op, int (*parts)[4], int count)
{
    SDL_GPUStorageTextureReadWriteBinding io[3];
    SDL_GPUComputePass *pass;
    if (count == 0) {
        return;
    }
    SDL_zeroa(io);
    io[0].texture = to;
    io[0].cycle = cycle;
    io[1].texture = color3d; /* read only */
    io[2].texture = behind; /* read only */
    pass = SDL_BeginGPUComputePass(cmd, io, behind != NULL ? 3 : 2, NULL, 0);
    SDL_BindGPUComputePipeline(pass, behind != NULL ? only3d_behind : only3d);
    for (int k = 0; k < count; ++k) {
        op->origin_x = (uint32_t)parts[k][0];
        op->origin_y = (uint32_t)parts[k][1];
        op->end_x = (uint32_t)parts[k][2];
        op->end_y = (uint32_t)parts[k][3];
        SDL_PushGPUComputeUniformData(cmd, 0, op, sizeof(*op));
        SDL_DispatchGPUCompute(pass, (op->end_x - op->origin_x + 7u) / 8u, (op->end_y - op->origin_y + 7u) / 8u, 1);
    }
    SDL_EndGPUComputePass(pass);
}

/* An engine's parts told apart when its records were made: [0] records2d.hlsl's, [1] where nothing but the 3D shows,
 * [2] where the 3D changes nothing (final2d.hlsl's), [3] where it does that or lies over one colour (over2d.hlsl's),
 * DS pixels; `ok` 0: not told apart, records2d.hlsl draws the parts as they are. */
#define SORTED_SETS 4
#define SORTED_PARTS 96
#define SORTED_TILE 8 /* DS pixels: whole dispatch groups at any scale */
static struct {
    int ok, count[SORTED_SETS], part[SORTED_SETS][SORTED_PARTS][4];
    int tiles[SORTED_SETS]; /* (KHDAYS_PERF's) */
} sorted[2];

/* final2d.hlsl's constant buffer, register for register. */
typedef struct Final2dParams {
    uint32_t from_x, from_y, end_x, end_y, scale, columns;
    float dots;
    uint32_t unused;
} Final2dParams;

/* over2d.hlsl's, register for register. */
typedef struct Over2dParams {
    uint32_t from_x, from_y, end_x, end_y, scale, columns;
    float dots;
    uint32_t form, fine, blendw, master, offset_x;
    float texels;
    uint32_t moved, wrap, unused;
} Over2dParams;

/* `d`: the description the records were made of. */
static void sort_parts(int e, const uint32_t *d, const uint32_t *records, int columns, int scale, int (*parts)[4],
                       int part_count)
{
    const int by_3d = khdays_gfx_only3d_can(d);
    const int may_final = final2d != NULL && !gpu_skip("final");
    const int may_over = over2d != NULL && !gpu_skip("over") && khdays_gfx_over_can(d);
    static uint8_t kind[KHDAYS_FRAME_H / SORTED_TILE][KHDAYS_GPU2D_MAX_COLUMNS / SORTED_TILE + 1]; /* 0: in no part */
    const int across = (columns + SORTED_TILE - 1) / SORTED_TILE, down = KHDAYS_FRAME_H / SORTED_TILE;
    SDL_zero(sorted[e]);
    if (e == 0) {
        empty_2d.ok = 0;
    }
    if (across > (int)SDL_arraysize(kind[0])) {
        return;
    }
    SDL_zeroa(kind);
    for (int k = 0; k < part_count; ++k) {
        const int x1 = SDL_min(parts[k][2], columns), y1 = SDL_min(parts[k][3], KHDAYS_FRAME_H);
        if (parts[k][0] % SORTED_TILE != 0 || parts[k][1] % SORTED_TILE != 0 ||
            (x1 % SORTED_TILE != 0 && x1 != columns) || y1 % SORTED_TILE != 0) {
            return;
        }
        for (int y = parts[k][1]; y < y1; y += SORTED_TILE) {
            for (int x = parts[k][0]; x < x1; x += SORTED_TILE) {
                int only = by_3d, final = may_final, over = may_over;
                for (int row = y; row < y + SORTED_TILE && (only || final || over); ++row) {
                    for (int at = x; at < SDL_min(x + SORTED_TILE, columns) && (only || final || over); ++at) {
                        const uint32_t *record = records + (size_t)(row * columns + at) * KHDAYS_RECORD_WORDS;
                        only = only && khdays_gfx_record_only3d(record);
                        final = final && khdays_gfx_record_final(records, record, scale);
                        over = over && khdays_gfx_record_over(d, records, record, scale);
                    }
                }
                kind[y / SORTED_TILE][x / SORTED_TILE] = (uint8_t)(only ? 2 : final ? 3 : over ? 4 : 1);
            }
        }
    }
    if (e == 0 && by_3d && columns == KHDAYS_FRAME_W) {
        for (int ty = 0; ty < down; ++ty) {
            for (int tx = 0; tx < across; ++tx) {
                empty_2d.tile[ty][tx] = kind[ty][tx] == 2;
            }
        }
        empty_2d.ok = 1;
    }
    for (int ty = 0; ty < down; ++ty) {
        for (int tx = 0, end; tx < across; tx = end) {
            const int set = kind[ty][tx] - 1;
            int joined = 0;
            for (end = tx + 1; end < across && kind[ty][end] == kind[ty][tx]; ++end) {
            }
            if (set < 0) {
                continue;
            }
            sorted[e].tiles[set] += end - tx;
            for (int k = 0; k < sorted[e].count[set] && !joined; ++k) {
                int *const r = sorted[e].part[set][k];
                if (r[3] == ty * SORTED_TILE && r[0] == tx * SORTED_TILE && r[2] == SDL_min(end * SORTED_TILE, columns)) {
                    r[3] += SORTED_TILE; /* the part above, as wide: grown down */
                    joined = 1;
                }
            }
            if (!joined) {
                int *const r = sorted[e].part[set][sorted[e].count[set]];
                if (sorted[e].count[set] == SORTED_PARTS) {
                    return;
                }
                ++sorted[e].count[set];
                r[0] = tx * SORTED_TILE;
                r[1] = ty * SORTED_TILE;
                r[2] = SDL_min(end * SORTED_TILE, columns);
                r[3] = (ty + 1) * SORTED_TILE;
            }
        }
    }
    sorted[e].ok = 1;
}

static void cpu_close(void)
{
    khdays_cpu_2d_close();
    for (int e = 0; e < 2; ++e) {
        if (cpu_records[e] != NULL)
            SDL_ReleaseGPUBuffer(device, cpu_records[e]);
        if (cpu_upload[e] != NULL)
            SDL_ReleaseGPUTransferBuffer(device, cpu_upload[e]);
        cpu_records[e] = NULL;
        cpu_upload[e] = NULL;
        cpu_records_bytes[e] = cpu_upload_bytes[e] = 0u;
        cpu_kept[e].ok = 0;
    }
    if (records_pipeline != NULL)
        SDL_ReleaseGPUComputePipeline(device, records_pipeline);
    records_pipeline = NULL;
}

/* KHDAYS_PERF: why engine e's screen is the card's all the same, when the reason changes. Gives 0, cpu_screen's no. */
static int cpu_left(int e, const char *why, uint32_t id)
{
    static const char *said[2];
    static uint32_t said_id[2];
    if ((said[e] != why || said_id[e] != id) && SDL_getenv("KHDAYS_PERF") != NULL) {
        const char *name = id != 0u ? khdays_textures_name((int)id - 1) : NULL;
        fprintf(stderr, "host: engine %c's 2D composed on the card: %s%s%s\n", e == 0 ? 'A' : 'B', why,
                id != 0u ? " " : "", id == 0u ? "" : name != NULL ? name : "(no name)");
    }
    said[e] = why;
    said_id[e] = id;
    return 0;
}

/* The pictures engine e's tiles come from (the package's hd2d), by the ids its words give, and those ids; how many
 * there are, or -1 when one can't be read here. */
static int cpu_sheets(const KhdaysFramePackage *p, int e, KhdaysRecordsSheet *sheets, int *ids)
{
    static uint8_t listed[KHDAYS_RECORDS_SHEETS];
    const size_t from = (size_t)(e == 0 ? KHDAYS_2D_ABG : KHDAYS_2D_BBG) * KHDAYS_FRAME_HD2D_PAGE_WORDS;
    const size_t to = (size_t)(e == 0 ? KHDAYS_2D_BBG : KHDAYS_2D_ABGEXT) * KHDAYS_FRAME_HD2D_PAGE_WORDS;
    int n = 0;
    SDL_zeroa(listed);
    for (size_t i = from; i < to; ++i) {
        const uint32_t id = (p->hd2d[i] >> 20) - 1u;
        const KhdaysTextureReplacement *r;
        if (p->hd2d[i] >> 20 == 0u || listed[id]) {
            continue;
        }
        r = khdays_textures_replacement((int)id);
        sheets[id].texels = khdays_gpu_hd_texels(id, &sheets[id].info);
        if (r == NULL || sheets[id].texels == NULL || khdays_sequence_gpu_drew(id)) {
            return -1;
        }
        sheets[id].width = (uint32_t)r->width;
        sheets[id].height = (uint32_t)r->height;
        listed[id] = 1;
        ids[n++] = (int)id;
    }
    return n;
}

/* Engine `e`'s screen composed by the CPU, the card's 3D (`io`: the screen, then the 3D's targets and the HUD's as
 * compose2d.hlsl takes them) put in by records2d.hlsl. 0: not by the CPU, nothing done; the card composes it. */
static int cpu_screen(SDL_GPUCommandBuffer *cmd, const KhdaysFramePackage *p, int e, const Compose2dParams *cp,
                      int (*parts)[4], int part_count, const SDL_GPUStorageTextureReadWriteBinding io[7])
{
    static const int area_to[AREAS - 1] = {KHDAYS_AREA_ABG,    KHDAYS_AREA_AOBJ,    KHDAYS_AREA_BBG,    KHDAYS_AREA_BOBJ,
                                           KHDAYS_AREA_ABGEXT, KHDAYS_AREA_AOBJEXT, KHDAYS_AREA_BBGEXT, KHDAYS_AREA_BOBJEXT};
    static KhdaysVramPages pages;
    static int reading[CPU_IMAGES_MOST];
    static KhdaysRecordsSheet sheets[KHDAYS_RECORDS_SHEETS];
    static int sheet_ids[KHDAYS_RECORDS_SHEETS];
    int nsheets = 0;
    const uint32_t *const d = (const uint32_t *)kept[e].sent; /* the description as the card has it, and what follows it */
    const uint32_t count = p->elements[e].count;
    KhdaysGfxMemory m;
    KhdaysRecordsJob job;
    CpuKept how;
    const uint32_t *made = NULL;
    size_t bytes = 0;
    int with3d, again, nreading = 0;
    if (cpu_2d < 0) {
        khdays_gfx_render_set_cpu_2d(0);
    }
    if (!cpu_2d || reference || checked_whole() || kept[e].sent_bytes == 0 || d == NULL ||
        part_count > ONE_READS || gpu_skip("cpu2d")) {
        return 0;
    }
    with3d = khdays_gfx_records_need_3d(d);
    if (with3d && cp->source3d != 2u) {
        return cpu_left(e, "the 3D is not the card's", 0u);
    }
    SDL_zero(m);
    if (count != 0) {
        m.elements = d + DESC_BYTES / 4u;
    }
    if (d[KD_LEFT_OUT] != 0) {
        m.left_out_cells = p->left_out_cells[e];
        m.left_out_obj = p->left_out_obj[e];
    }
    if (d[KD_ELEMENTS] > count || !khdays_gfx_records_can(d, &m)) {
        return cpu_left(e, "an element in the 3D's layer, or an odd description", 0u);
    }
    SDL_zero(how); /* (its padding too: compared by its bytes) */
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t *r = m.elements + (size_t)i * KE_WORDS;
        const uint32_t id = r[KE_IMAGE];
        uint32_t changed = 0;
        if ((r[KE_SLOT] & KES_OVERLAY) || ((r[KE_SLOT] & KES_PICTURE) && (d[KD_FLAGS] & KDF_SPLIT))) {
            continue; /* not drawn in the composition */
        }
        if (!cpu_image(id, &changed)) {
            return cpu_left(e, "a picture only the card has:", id + 1u);
        }
        how.versions = how.versions * 31u + changed;
    }
    if (records_pipeline == NULL && with3d) {
        static int refused;
        if (!refused) {
            records_pipeline = make_pipeline_rw(records2d_cs_dxil, records2d_cs_dxil_size, records2d_cs_spirv,
                                                records2d_cs_spirv_size, records2d_cs_msl, records2d_cs_msl_size,
                                                RECORDS2D_CS_ENTRY, 1, 5, 0, 2);
            refused = records_pipeline == NULL;
            if (refused) {
                fprintf(stderr, "host: the 2D composed on the CPU: the card refused its pass (%s)\n", SDL_GetError());
            }
        }
        if (records_pipeline == NULL) {
            return 0;
        }
    }
    how.scale = (int)cp->scale;
    how.columns = screen_columns[e];
    how.part_count = part_count;
    memcpy(how.parts, parts, sizeof(parts[0]) * (size_t)part_count);
    nsheets = cpu_sheets(p, e, sheets, sheet_ids);
    if (nsheets < 0) {
        return cpu_left(e, "a sheet of tiles only the card has", 0u);
    }
    for (int i = 0; i < nsheets; ++i) {
        how.versions = how.versions * 31u + khdays_textures_version(sheet_ids[i]);
    }
    how.with3d = with3d;
    again = cpu_kept[e].ok && !cpu_kept[e].stale && !sent_changed[e] && (with3d || cpu_shown[e] == screen[e]) &&
            memcmp(&cpu_kept[e].how, &how, sizeof(how)) == 0;
    if (!again) {
        memset(&pages, 0, sizeof(pages));
        for (int a = 0; a < AREAS - 1; ++a) {
            for (int n = 0; n < area[a].pages; ++n) {
                pages.page[area_to[a]][n] = (uint8_t *)p->mem2d + ((size_t)area[a].first + (size_t)n) * PAGE;
            }
        }
        m.vram = &pages;
        m.palette = p->palette2d;
        m.bank[d[KD_VRAM] & 3] = p->mem2d + (size_t)KHDAYS_2D_VRAM * PAGE;
        m.element_texels = cpu_texels;
        SDL_zero(job);
        job.desc = d;
        job.memory = &m;
        job.sprite_rows = (const uint32_t *)(kept[e].sent + kept[e].sent_bytes - SPRITE_ROW_BYTES);
        job.scale = (int)cp->scale;
        job.columns = screen_columns[e];
        job.parts = (const int (*)[4])parts;
        job.part_count = part_count;
        if (nsheets > 0) {
            job.hd_bg = p->hd2d + (size_t)(e == 0 ? KHDAYS_2D_ABG : KHDAYS_2D_BBG) * KHDAYS_FRAME_HD2D_PAGE_WORDS;
            job.hd_obj = p->hd2d + (size_t)(e == 0 ? KHDAYS_2D_AOBJ : KHDAYS_2D_BOBJ) * KHDAYS_FRAME_HD2D_PAGE_WORDS;
            job.sheets = sheets;
        }
        /* the pictures the runtime rewrites as it goes (a movie's): not while they are read */
        for (uint32_t i = 0; i < count + (uint32_t)nsheets; ++i) {
            const int id = i < count ? (int)m.elements[(size_t)i * KE_WORDS + KE_IMAGE] : sheet_ids[i - count];
            int held = (i < count && (m.elements[(size_t)i * KE_WORDS + KE_SLOT] & KES_OVERLAY) != 0u) ||
                       khdays_textures_version(id) == 0u;
            for (int k = 0; k < nreading && !held; ++k) {
                held = reading[k] == id;
            }
            if (!held && nreading == CPU_IMAGES_MOST) {
                for (int k = 0; k < nreading; ++k) {
                    khdays_textures_read_end(reading[k]);
                }
                return 0;
            }
            if (!held) {
                khdays_textures_read_begin(id);
                reading[nreading++] = id;
            }
        }
        made = khdays_cpu_2d_compose(e, &job, &bytes);
        for (int k = 0; k < nreading; ++k) {
            khdays_textures_read_end(reading[k]);
        }
        cpu_kept[e].ok = 0;
        if (made == NULL || !cpu_buffers(e, (uint32_t)bytes, with3d)) {
            return 0;
        }
        {
            void *mapped = SDL_MapGPUTransferBuffer(device, cpu_upload[e], true);
            SDL_GPUCopyPass *copy;
            if (mapped == NULL) {
                return 0;
            }
            memcpy(mapped, made, bytes);
            SDL_UnmapGPUTransferBuffer(device, cpu_upload[e]);
            copy = SDL_BeginGPUCopyPass(cmd);
            if (with3d) {
                const SDL_GPUTransferBufferLocation from = {cpu_upload[e], 0};
                const SDL_GPUBufferRegion to = {cpu_records[e], 0, (Uint32)bytes};
                SDL_UploadToGPUBuffer(copy, &from, &to, true);
            } else {
                SDL_GPUTextureTransferInfo from;
                SDL_GPUTextureRegion to;
                SDL_zero(from);
                from.transfer_buffer = cpu_upload[e];
                from.pixels_per_row = cp->width;
                from.rows_per_layer = cp->height;
                SDL_zero(to);
                to.texture = screen[e];
                to.w = cp->width;
                to.h = cp->height;
                to.d = 1;
                SDL_UploadToGPUTexture(copy, &from, &to, true);
            }
            SDL_EndGPUCopyPass(copy);
        }
        if (e == 0) {
            empty_2d.ok = 0;
        }
        if (with3d) {
            sorted[e].ok = 0;
            sort_parts(e, d, made, screen_columns[e], (int)cp->scale, parts, part_count);
        }
        cpu_kept[e].ok = 1;
        cpu_shown[e] = with3d ? NULL : screen[e];
        cpu_kept[e].stale = sent_changed[e] = 0;
        cpu_kept[e].how = how;
    }
    if (with3d) {
        SDL_GPUStorageTextureReadWriteBinding rio[5];
        SDL_GPUComputePass *pass;
        Records2dParams rp;
        const int apart = only3d_reads(cp->disp3dcnt, cp->hud3d, cp->scale, cp->scale3d, cp->smooth3d);
        SDL_zeroa(rio);
        rio[0] = io[2];
        rio[0].cycle = true;
        rio[1].texture = io[0].texture;
        rio[2].texture = io[1].texture;
        rio[3].texture = io[3].texture;
        rio[4].texture = io[4].texture;
        SDL_zero(rp);
        rp.columns = (uint32_t)screen_columns[e];
        rp.desc_flags = d[KD_FLAGS];
        rp.desc_blend = d[KD_BLEND];
        rp.desc_coef = d[KD_COEF];
        rp.desc_master = d[KD_MASTER];
        rp.desc_backdrop = d[KD_BACKDROP];
        rp.desc_hofs3d = d[KD_HOFS3D];
        rp.desc_wide = d[KD_WIDE];
        pass = SDL_BeginGPUComputePass(cmd, rio, 5, NULL, 0);
        SDL_BindGPUComputePipeline(pass, records_pipeline);
        SDL_BindGPUComputeStorageBuffers(pass, 0, &cpu_records[e], 1);
        compose_params(cmd, cp);
        /* the parts of only3d.hlsl and over2d.hlsl are its too when they cannot read the 3D */
        for (int set = 0; set < (sorted[e].ok && !apart ? SORTED_SETS : 1); ++set) {
            if (set == 2) {
                continue;
            }
            int(*const mixed)[4] = sorted[e].ok ? sorted[e].part[set] : parts;
            const int mixed_count = sorted[e].ok ? sorted[e].count[set] : part_count;
            for (int k = 0; k < mixed_count; ++k) {
                const int *const r = mixed[k];
                rp.from_x = (uint32_t)r[0];
                rp.from_y = (uint32_t)r[1];
                rp.dots_w = (uint32_t)SDL_min(r[2], screen_columns[e]);
                rp.dots_h = (uint32_t)SDL_min(r[3], KHDAYS_FRAME_H);
                SDL_PushGPUComputeUniformData(cmd, 1, &rp, sizeof(rp));
                SDL_DispatchGPUCompute(pass, ((uint32_t)(r[2] - r[0]) * cp->scale + 7u) / 8u,
                                       ((uint32_t)(r[3] - r[1]) * cp->scale + 7u) / 8u, 1);
            }
        }
        SDL_EndGPUComputePass(pass);
        if (sorted[e].ok && sorted[e].count[2] > 0) {
            SDL_GPUStorageTextureReadWriteBinding to;
            Final2dParams fp;
            SDL_zero(to);
            to.texture = io[2].texture;
            SDL_zero(fp);
            fp.scale = cp->scale;
            fp.columns = (uint32_t)screen_columns[e];
            fp.dots = 1.0f / (float)cp->scale;
            pass = SDL_BeginGPUComputePass(cmd, &to, 1, NULL, 0);
            SDL_BindGPUComputePipeline(pass, final2d);
            SDL_BindGPUComputeStorageBuffers(pass, 0, &cpu_records[e], 1);
            for (int k = 0; k < sorted[e].count[2]; ++k) {
                const int *const r = sorted[e].part[2][k];
                fp.from_x = (uint32_t)r[0];
                fp.from_y = (uint32_t)r[1];
                fp.end_x = (uint32_t)SDL_min(r[2], screen_columns[e]);
                fp.end_y = (uint32_t)SDL_min(r[3], KHDAYS_FRAME_H);
                SDL_PushGPUComputeUniformData(cmd, 0, &fp, sizeof(fp));
                SDL_DispatchGPUCompute(pass, ((fp.end_x - fp.from_x) * fp.scale + 7u) / 8u,
                                       ((fp.end_y - fp.from_y) * fp.scale + 7u) / 8u, 1);
            }
            SDL_EndGPUComputePass(pass);
        }
        if (sorted[e].ok && apart && sorted[e].count[3] > 0) {
            SDL_GPUStorageTextureReadWriteBinding to[2];
            Over2dParams vp;
            SDL_zeroa(to);
            to[0].texture = io[2].texture;
            to[1].texture = io[0].texture; /* read only */
            SDL_zero(vp);
            vp.scale = cp->scale;
            vp.columns = (uint32_t)screen_columns[e];
            vp.dots = 1.0f / (float)cp->scale;
            vp.form = khdays_gfx_only3d_form(d);
            vp.fine = (d[KD_FLAGS] & KDF_FINE) != 0u;
            vp.blendw = d[KD_BLEND];
            vp.master = d[KD_MASTER];
            vp.offset_x = cp->offset3d * cp->scale3d;
            vp.texels = (float)cp->scale3d / (float)cp->scale;
            if (d[KD_HOFS3D] != 0u) {
                vp.moved = (d[KD_HOFS3D] & 511u) * cp->scale3d;
                vp.wrap = 512u * cp->scale3d;
            }
            pass = SDL_BeginGPUComputePass(cmd, to, 2, NULL, 0);
            SDL_BindGPUComputePipeline(pass, over2d);
            SDL_BindGPUComputeStorageBuffers(pass, 0, &cpu_records[e], 1);
            for (int k = 0; k < sorted[e].count[3]; ++k) {
                const int *const r = sorted[e].part[3][k];
                vp.from_x = (uint32_t)r[0];
                vp.from_y = (uint32_t)r[1];
                vp.end_x = (uint32_t)SDL_min(r[2], screen_columns[e]);
                vp.end_y = (uint32_t)SDL_min(r[3], KHDAYS_FRAME_H);
                SDL_PushGPUComputeUniformData(cmd, 0, &vp, sizeof(vp));
                SDL_DispatchGPUCompute(pass, ((vp.end_x - vp.from_x) * vp.scale + 7u) / 8u,
                                       ((vp.end_y - vp.from_y) * vp.scale + 7u) / 8u, 1);
            }
            SDL_EndGPUComputePass(pass);
        }
        if (sorted[e].ok && apart) {
            static int texels[SORTED_PARTS][4];
            Only3dParams op;
            for (int k = 0; k < sorted[e].count[1]; ++k) {
                for (int i = 0; i < 4; ++i) {
                    texels[k][i] = sorted[e].part[1][k][i] * (int)cp->scale;
                }
            }
            SDL_zero(op);
            op.offset_x = cp->offset3d * cp->scale3d;
            op.shrink = cp->scale / cp->scale3d;
            op.form = khdays_gfx_only3d_form(d);
            op.fine = (d[KD_FLAGS] & KDF_FINE) != 0u;
            op.blends = khdays_gfx_only3d_blends(d);
            op.under = d[KD_BACKDROP];
            op.master = d[KD_MASTER];
            draw_only3d(cmd, io[2].texture, false, io[0].texture, NULL, &op, texels, sorted[e].count[1]);
        }
    }
    {
        /* KHDAYS_PERF: what it took, every 300 pictures */
        static int asked = -1, pictures[2], reused[2];
        static float ms[2];
        if (asked < 0) {
            asked = SDL_getenv("KHDAYS_PERF") != NULL;
        }
        reused[e] += again;
        ms[e] += again ? 0.0f : khdays_cpu_2d_ms();
        if (asked && ++pictures[e] == 300) {
            fprintf(stderr,
                    "host: engine %c's 2D composed on the CPU: %.2f ms each, %d of 300 used again; the last: %d tiles of "
                    "8 x 8 with both in %d parts, %d with the 3D alone in %d, %d with the 2D alone in %d, %d with the 3D over it in %d\n",
                    e == 0 ? 'A' : 'B', (double)(ms[e] / (float)SDL_max(300 - reused[e], 1)), reused[e],
                    sorted[e].tiles[0], sorted[e].count[0], sorted[e].tiles[1], sorted[e].count[1],
                    sorted[e].tiles[2], sorted[e].count[2], sorted[e].tiles[3], sorted[e].count[3]);
            pictures[e] = reused[e] = 0;
            ms[e] = 0.0f;
        }
    }
    return 1;
}

/* The 3D read between its texels where the 2D is drawn finer than it (khdays_gfx_render_set_smooth_3d). */
static int smooth3d;

/* The images the port's own sequences draw (the KH2 HUD's), and the HD replacements the card does not have yet. */
static int draw_images(SDL_GPUCommandBuffer *cmd, const KhdaysFramePackage *p)
{
    return khdays_gpu_hd_sync(cmd) && khdays_sequence_gpu_draw(device, cmd, &p->sequence_image) &&
           khdays_sequence_gpu_draw(device, cmd, &p->enemy_image);
}

/* Whether an animated picture's pieces are the rasterizer's, not onescreen.hlsl's to look through texel by texel.
 * KHDAYS_GPU_SKIP=quads: texel by texel, to compare */
static int pieces_as_quads(const KhdaysOneScreenDraw *one)
{
    return khdays_gpu_pieces_ready() && !reference && !checked_whole() && !gpu_skip("quads") && one->animated &&
           one->backdrop != NULL && one->piece_count > 0;
}

/* The one-screen picture's animated backdrop drawn as quads at the picture's own texels, where `op` places it, and
 * `op` made to read it as any other picture, a texel for a texel. `backdrop` (the atlas) again, `op` as it was, when
 * the card refuses. */
static SDL_GPUTexture *quads_behind(SDL_GPUCommandBuffer *cmd, const KhdaysOneScreenDraw *one, SDL_GPUTexture *backdrop,
                                    OneScreenParams *op)
{
    KhdaysPiecesDraw d;
    SDL_GPUTexture *made;
    int w, h;
    SDL_zero(d);
    d.atlas = backdrop;
    d.atlas_w = one->backdrop_w;
    d.atlas_h = one->backdrop_h;
    d.pieces = one->pieces;
    d.piece_count = one->piece_count;
    d.ground = one->ground & 0xffffffu;
    d.picture_w = one->picture_w > 0 ? one->picture_w : one->backdrop_w;
    d.picture_h = one->picture_h > 0 ? one->picture_h : one->backdrop_h;
    d.scale = op->backdrop_scale;
    d.at_x = op->backdrop_x;
    d.at_y = op->backdrop_y;
    d.width = (int)op->width;
    d.height = (int)op->height;
    d.stored = 1;
    if (!khdays_gpu_pieces_draw(cmd, &d)) {
        fprintf(stderr, "host: the animated picture's quads: refused (%s); worked out texel by texel\n", SDL_GetError());
        return backdrop;
    }
    made = khdays_gpu_pieces_texture(1, &w, &h);
    op->animated = 0u;
    op->backdrop_w = (uint32_t)w;
    op->backdrop_h = (uint32_t)h;
    op->backdrop_scale = 1.0f;
    op->backdrop_x = op->backdrop_y = 0.0f;
    return made;
}

int khdays_gfx_render_draws_quads(const KhdaysFramePackage *p, const KhdaysOneScreenDraw *one)
{
    /* nothing but the animated picture: no shape of the DS's screens, no 3D, no screen kept or read back whole, one
     * brightness over it all */
    return pieces_as_quads(one) && (p->wants & KHDAYS_WANT_2D) && !p->capture && one->hide3d_all &&
           one->shape_count == 0 && one->picture_w > 0 && one->picture_h > 0 &&
           one->shop_screens[0] == 0u && one->shop_screens[1] == 0u && one->rule != (int)KOB_HALVES;
}

/* The animated picture as quads, at the size shown (khdays_gfx_render_draws_quads said it can be): at once as
 * sharp as the window and nothing to shrink. */
static int draw_quads(const KhdaysFramePackage *p, int scale, const KhdaysOneScreenDraw *one)
{
    const uint32_t upper = p->desc2d[p->upper][KD_MASTER] & 0xffffu, lower = p->desc2d[!p->upper][KD_MASTER] & 0xffffu;
    const float size = shown > 0.0f ? shown : (float)scale;
    SDL_GPUCommandBuffer *cmd;
    KhdaysPiecesDraw d;
    hold_capture(p, 1); /* before this package's picture replaces the previous one */
    cmd = SDL_AcquireGPUCommandBuffer(device);
    if (cmd == NULL) {
        return 0;
    }
    if (!draw_images(cmd, p)) {
        SDL_CancelGPUCommandBuffer(cmd);
        valid = 0;
        return 0;
    }
    SDL_zero(d);
    d.atlas = backdrop_on_card(cmd, one);
    d.atlas_w = one->backdrop_w;
    d.atlas_h = one->backdrop_h;
    d.pieces = one->pieces;
    d.piece_count = d.atlas != no_backdrop ? one->piece_count : 0;
    d.ground = one->ground & 0xffffffu;
    d.picture_w = one->picture_w;
    d.picture_h = one->picture_h;
    d.width = SDL_max((int)SDL_lroundf((float)one->columns * size), 1);
    d.height = SDL_max((int)SDL_lroundf((float)KHDAYS_FRAME_H * size), 1);
    {
        /* placed as draw() places it for onescreen.hlsl */
        const float sw = (float)d.width / (float)d.picture_w, sh = (float)d.height / (float)d.picture_h;
        d.scale = (sw > sh) != (one->backdrop_fit != 0) ? sw : sh;
        d.at_x = ((float)d.width - (float)d.picture_w * d.scale) * one->backdrop_ax;
        d.at_y = ((float)d.height - (float)d.picture_h * d.scale) * one->backdrop_ay;
    }
    /* the brightness ko_pixel gives a texel no shape reaches (gfx/onescreen.h) */
    d.master = one->rule == (int)KOB_UPPER   ? upper
               : one->rule == (int)KOB_LOWER ? lower
               : one->rule == (int)KOB_OWN   ? 0u
               : (lower >> 14) == 2u         ? lower
                                             : upper;
    if (!khdays_gpu_pieces_draw(cmd, &d)) {
        fprintf(stderr, "host: the animated picture's quads: refused (%s); worked out texel by texel\n", SDL_GetError());
        (void)SDL_SubmitGPUCommandBuffer(cmd); /* (what was sent above is the card's already) */
        return 0;
    }
    if (!gpu_submit_timed(device, cmd, "quads")) {
        valid = 0;
        return 0;
    }
    quads_drawn = 1;
    quads_columns = one->columns;
    rows_drawn = 0;
    return 1;
}

/* `scale`: engine A's 2D scale (the one-screen picture's too); `scale_b`: engine B's. */
static int draw(const KhdaysFramePackage *p, int scale, int scale_b, int scale3d, int raster,
                const KhdaysOneScreenDraw *one)
{
    const int binned = one != NULL && one->animated && one->piece_count > 0 && !pieces_as_quads(one) &&
                       bin_pieces(one->pieces, one->piece_count, one->picture_w > 0 ? one->picture_w : one->backdrop_w,
                                  one->picture_h > 0 ? one->picture_h : one->backdrop_h);
    const uint32_t bin_bytes = binned ? bins_words * 4u : 0u;
    int changed[KHDAYS_FRAME_2D_PAGES], nchanged = 0;
    int hd_changed[KHDAYS_FRAME_HD2D_PAGES], nhd = 0;
    const int has3d = (p->wants & KHDAYS_WANT_3D) != 0;
    const uint32_t fixed = 2u * KHDAYS_DESC_WORDS * 4u + 2u * 0x400u + (has3d ? KHDAYS_FRAME_PIXELS * 4u : 0u) +
                           element_bytes(p, 0) + element_bytes(p, 1) +
                           (one != NULL ? (uint32_t)one->shape_count * KO_WORDS * 4u + (uint32_t)one->key_count * 4u +
                                              (uint32_t)one->piece_count * PIECE_BYTES + bin_bytes
                                        : 0u);
    uint32_t size, at;
    uint8_t *mapped;
    SDL_GPUCommandBuffer *cmd;
    SDL_GPUTexture *color3d = NULL, *attr3d = NULL;
    int raster_columns = 0;
    /* Engine A is wider than the DS's only when its 3D is drawn as wide. For the one-screen picture its 2D
     * stays at the DS's 256 columns, apart from the 3D drawn as wide as the picture. */
    uint32_t wide = raster && one == NULL ? p->desc2d[0][KD_WIDE] : 0;
    /* the one-screen picture showing engine A, the lower screen, whole with its 3D (the story's Panels page:
     * onescreen.c camp_cards): its 2D composed with the 3D, as two screens are, not apart from it */
    const int whole_a = one != NULL && one->lower_whole && p->upper != 0;
    int columns_a;
    const uint32_t shape_bytes = one != NULL ? (uint32_t)one->shape_count * KO_WORDS * 4u : 0u;
    const uint32_t key_bytes = one != NULL ? (uint32_t)one->key_count * 4u : 0u;
    const uint32_t piece_bytes =
        one != NULL ? (uint32_t)one->piece_count * PIECE_BYTES + bin_bytes : 0u; /* and the bins */
    /* the Moogle Shop's screens wanted apart (khdays_gfx_render_shop): each one's screen and variant, their
     * descriptions' bytes, and where each engine's description is in the upload */
    int shop_count = 0, shop_s[2 * KHDAYS_SHOP_VARIANTS], shop_v[2 * KHDAYS_SHOP_VARIANTS];
    uint32_t shop_bytes, engine_at[2] = {0, 0}, shop_tail_at[2 * KHDAYS_SHOP_VARIANTS];
    /* a screen blend (take_capture); while engine A shows a bank, it is composed as its layers and 3D,
     * as the capture takes it */
    CapturePlan plan;
    int blend, layers;
    plan_capture(p, &plan);
    blend = raster && (plan.show >= 0 || plan.capture >= 0);
    layers = raster && plan_layers(p, &plan);
    if (trace_capture() && (p->desc2d[0][KD_FLAGS] & KDF_DISPLAY_MASK) == 2u && !blend) {
        fprintf(stderr, "capture: frame %u, engine A shows bank %u at the DS's size (%s)\n", p->frame,
                (unsigned)(p->desc2d[0][KD_VRAM] & 3u), raster ? "no current copy of it" : "no 3D drawn");
    }
    if (device != NULL && (p->wants & KHDAYS_WANT_2D)) {
        hold_capture(p, one != NULL); /* before this package's pictures replace the previous ones */
    }
    if (raster && !khdays_raster3d_targets(&color3d, &attr3d, &raster_columns)) {
        SDL_SetError("the 3D at that resolution is not drawn");
        return 0;
    }
    if (layers && one == NULL && raster_columns > KHDAYS_FRAME_W) {
        wide = (uint32_t)(raster_columns - KHDAYS_FRAME_W) / 2u; /* as wide as its 3D, no HUD piece moved */
    }
    columns_a = KHDAYS_FRAME_W + 2 * (int)wide;
    if (raster && raster_columns != (one != NULL ? one->columns : columns_a)) {
        SDL_SetError("the 3D is not as wide as the 2D's description");
        return 0;
    }
    if (raster && (scale3d < 1 || scale3d > scale)) {
        SDL_SetError("the 3D is drawn finer than the 2D");
        return 0;
    }
    /* the HUD's 3D drawn apart at the 2D's scale (gpu_raster3d.h), when the rest is coarser */
    SDL_GPUTexture *hud_color = NULL, *hud_attr = NULL;
    int hud_columns = 0;
    const int hud = raster && scale3d < scale && khdays_raster3d_hud_targets(&hud_color, &hud_attr, &hud_columns) &&
                    hud_columns == raster_columns;
    if (device == NULL || !(p->wants & KHDAYS_WANT_2D) || !screens(scale, scale_b, columns_a)) {
        if (device != NULL && !(p->wants & KHDAYS_WANT_2D)) {
            SDL_SetError("the package has no 2D descriptions");
        }
        return 0;
    }
    if (one != NULL &&
        (!ensure_buffer(&shape_buffer, &shape_buffer_bytes, shape_bytes) ||
         !ensure_buffer(&key_buffer, &key_buffer_bytes, key_bytes) ||
         !ensure_buffer(&piece_buffer, &piece_buffer_bytes, piece_bytes) || !ensure_picture(one->columns, scale))) {
        valid = 0;
        return 0;
    }
    if (one != NULL) {
        for (int s = 0; s < 2; ++s) {
            for (int v = 0; v < KHDAYS_SHOP_VARIANTS; ++v) {
                if (one->shop_screens[s] & (v == KHDAYS_SHOP_NORMAL ? KHDAYS_SHOP_WANT_NORMAL : KHDAYS_SHOP_WANT_CUT)) {
                    shop_s[shop_count] = s;
                    shop_v[shop_count++] = v;
                }
            }
        }
        if (shop_count != 0 &&
            !ensure_shop(p, shop_count, shop_s, shop_v,
                         one->shop_scale >= 1 && one->shop_scale <= KHDAYS_SHOP_SCALE ? one->shop_scale
                                                                                      : KHDAYS_SHOP_SCALE)) {
            drop_shop_screens(); /* none: the page shows the CPU's */
            shop_count = 0;
        }
    }
    shop_bytes = (uint32_t)shop_count * KHDAYS_DESC_WORDS * 4u;
    for (int i = 0; i < shop_count; ++i) {
        if (one->shop_slide[shop_s[i]] != 0) {
            /* a slid screen's own palettes and elements, moved with its layers */
            shop_bytes += DESC_BYTES - KHDAYS_DESC_WORDS * 4u + element_bytes(p, engine_on(p, shop_s[i]));
        }
    }
    for (int e = 0; e < 2; ++e) {
        /* make room for this frame's elements after the description and its palettes */
        const uint32_t need = DESC_BYTES + element_bytes(p, e);
        if (need > desc_bytes[e]) {
            uint32_t bytes = desc_bytes[e] != 0 ? desc_bytes[e] : need; /* none after a failed one */
            while (bytes < need)
                bytes *= 2;
            SDL_ReleaseGPUBuffer(device, desc[e]);
            desc[e] = make_buffer(bytes);
            desc_bytes[e] = desc[e] != NULL ? bytes : 0;
            if (desc[e] == NULL) {
                valid = 0;
                return 0;
            }
        }
    }
    for (int n = 0; n < KHDAYS_FRAME_2D_PAGES; ++n) {
        if (!valid || version[n] != p->mem2d_version[n]) {
            changed[nchanged++] = n;
            version[n] = p->mem2d_version[n];
        }
    }
    for (int n = 0; n < KHDAYS_FRAME_HD2D_PAGES; ++n) {
        if (!valid || hd2d_version[n] != p->hd2d_version[n]) {
            hd_changed[nhd++] = n;
            hd2d_version[n] = p->hd2d_version[n];
        }
    }
    for (int k = 0; k < nchanged + nhd; ++k) {
        /* whose memory changed since its screen was composed (kept_screen): an engine's own areas, the bank
         * a VRAM display shows for both */
        uint32_t offset;
        const int a = area_of(k < nchanged ? changed[k] : hd_changed[k - nchanged], &offset);
        const int of_a = a == ABG || a == AOBJ || a == ABGEXT || a == AOBJEXT;
        const int of_b = a == BBG || a == BOBJ || a == BBGEXT || a == BOBJEXT;
        kept[0].stale |= !of_b;
        kept[1].stale |= !of_a;
        cpu_kept[0].stale |= !of_b;
        cpu_kept[1].stale |= !of_a;
    }
    valid = 1;
    size = fixed + shop_bytes + (uint32_t)nchanged * PAGE + (uint32_t)nhd * HD2D_PAGE;
    if (size > upload_size) {
        SDL_GPUTransferBufferCreateInfo info;
        if (upload != NULL) {
            SDL_ReleaseGPUTransferBuffer(device, upload);
        }
        SDL_zero(info);
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = size + size / 2;
        upload = SDL_CreateGPUTransferBuffer(device, &info);
        upload_size = upload != NULL ? info.size : 0;
        if (upload == NULL) {
            valid = 0;
            return 0;
        }
    }
    mapped = (uint8_t *)SDL_MapGPUTransferBuffer(device, upload, true);
    if (mapped == NULL) {
        valid = 0;
        return 0;
    }
    at = 0;
    int drop_elements = 0;
    for (int e = 0; e < 2; ++e) {
        engine_at[e] = at;
        memcpy(mapped + at, p->desc2d[e], KHDAYS_DESC_WORDS * 4);
        if (e == 0) {
            ((uint32_t *)(mapped + at))[KD_WIDE] = wide; /* 0: no wider 3D this frame, the DS's columns */
        }
        if (e == 0 && layers) {
            uint32_t *flags = &((uint32_t *)(mapped + at))[KD_FLAGS];
            *flags = (*flags & ~KDF_DISPLAY_MASK) | 1u;
        }
        if ((khdays_raster3d_fine() || (p->wants & KHDAYS_WANT_MOVIE)) &&
            (e == 1 || raster || !(((const uint32_t *)(mapped + at))[KD_FLAGS] & KDF_BG0_IS_3D))) {
            /* compose in 8 bits per channel (HD graphics, a movie's picture): for engine
             * A only when its 3D is drawn in 8 bits too, or it has no 3D */
            ((uint32_t *)(mapped + at))[KD_FLAGS] |= KDF_FINE;
        }
        if (SDL_getenv("KHDAYS_GPU_DROP") != NULL) {
            /* KHDAYS_GPU_DROP=bg0,bg1,bg2,bg3,el: left out of the description, to measure their cost */
            const char *drop = SDL_getenv("KHDAYS_GPU_DROP");
            uint32_t *d = (uint32_t *)(mapped + at);
            for (int b = 0; b < 4; ++b) {
                const char name[4] = {'b', 'g', (char)('0' + b), 0};
                if (SDL_strstr(drop, name) != NULL) {
                    d[KD_FLAGS] &= ~(1u << (KDF_BG_ON_SHIFT + b));
                }
            }
            if (SDL_strstr(drop, "obj") != NULL) {
                d[KD_FLAGS] &= ~KDF_OBJ_ON;
            }
            if (SDL_strstr(drop, "blend") != NULL) {
                d[KD_BLEND] = 0;
            }
            if (SDL_strstr(drop, "win") != NULL) {
                d[KD_FLAGS] &= ~(7u << KDF_WIN_ON_SHIFT);
            }
            drop_elements = SDL_strstr(drop, "el") != NULL; /* their records emptied below: the tail stays put */
        }
        if (one != NULL && e == 0 && whole_a) {
            /* engine A whole, its 3D in it (whole_a), without the master brightness: the port's screen draws the
             * game's fade itself */
            ((uint32_t *)(mapped + at))[KD_MASTER] = 0;
        } else if (one != NULL) {
            /* the one-screen picture's sources: the 2D apart from the 3D, in 8 bits, no master brightness */
            ((uint32_t *)(mapped + at))[KD_FLAGS] |= KDF_SPLIT | KDF_FINE;
        }
        compose_engine[e] =
            compose_for(((const uint32_t *)(mapped + at))[KD_WIDE], ((const uint32_t *)(mapped + at))[KD_FLAGS]);
        sent_flags[e] = ((const uint32_t *)(mapped + at))[KD_FLAGS]; /* (KDF_SPLIT, KDF_FINE: the card's, not the game's) */
        sent_wide[e] = ((const uint32_t *)(mapped + at))[KD_WIDE];
        sent_blend[e] = ((const uint32_t *)(mapped + at))[KD_BLEND];
        sent_coef[e] = ((const uint32_t *)(mapped + at))[KD_COEF];
        sent_master[e] = ((const uint32_t *)(mapped + at))[KD_MASTER];
        at += KHDAYS_DESC_WORDS * 4;
        memcpy(mapped + at, p->palette2d + 0x400 * e, 0x400);
        at += 0x400;
        if (p->elements[e].count != 0) {
            memcpy(mapped + at, p->elements[e].records, p->elements[e].count * KE_WORDS * 4u);
            for (uint32_t i = 0; drop_elements && i < p->elements[e].count; ++i) {
                ((uint32_t *)(mapped + at))[i * KE_WORDS + KE_IW] = 0;
            }
            at += p->elements[e].count * KE_WORDS * 4u;
        }
        if (p->desc2d[e][KD_LEFT_OUT] != 0) {
            memcpy(mapped + at, p->left_out_cells[e], KE_LEFT_CELL_WORDS * 4u);
            at += KE_LEFT_CELL_WORDS * 4u;
            memcpy(mapped + at, p->left_out_obj[e], KE_LEFT_OBJ_WORDS * 4u);
            at += KE_LEFT_OBJ_WORDS * 4u;
        }
        sprite_rows(p->desc2d[e], (uint32_t *)(mapped + at));
        at += SPRITE_ROW_BYTES;
        kept_sent(e, mapped + engine_at[e], at - engine_at[e]);
    }
    if (has3d) {
        memcpy(mapped + at, p->layer3d, KHDAYS_FRAME_PIXELS * 4);
        at += KHDAYS_FRAME_PIXELS * 4;
    }
    if (one != NULL) {
        memcpy(mapped + at, one->shapes, shape_bytes);
        at += shape_bytes;
        memcpy(mapped + at, one->keys, key_bytes);
        at += key_bytes;
        if (piece_bytes != 0) {
            memcpy(mapped + at, one->pieces, piece_bytes - bin_bytes);
            memcpy(mapped + at + piece_bytes - bin_bytes, bins, bin_bytes);
        }
        at += piece_bytes;
        for (int i = 0; i < shop_count; ++i) {
            const int e = engine_on(p, shop_s[i]), slide = one->shop_slide[shop_s[i]];
            shop_description(p->desc2d[e], (uint32_t *)(mapped + at), shop_v[i], one->shop_fade[shop_s[i]],
                             one->shop_cut_layers[shop_s[i]], one->shop_with3d[shop_s[i]], slide);
            at += KHDAYS_DESC_WORDS * 4u;
            shop_tail_at[i] = 0;
            if (slide != 0) {
                /* the elements (0.1.4's HD text: places on the screen as it is) slid back with the layers and
                 * sprites, or the words of the view shown stay over the other's */
                const uint32_t tail = DESC_BYTES - KHDAYS_DESC_WORDS * 4u + element_bytes(p, e);
                uint8_t *records = mapped + at + 0x400u;
                memcpy(mapped + at, mapped + engine_at[e] + KHDAYS_DESC_WORDS * 4u, tail);
                for (uint32_t k = 0; k < p->elements[e].count; ++k) {
                    float x;
                    memcpy(&x, records + (k * KE_WORDS + KE_X) * 4u, 4);
                    x += (float)slide;
                    memcpy(records + (k * KE_WORDS + KE_X) * 4u, &x, 4);
                }
                shop_tail_at[i] = at;
                at += tail;
            }
        }
    }
    for (int k = 0; k < nchanged; ++k) {
        memcpy(mapped + at + (uint32_t)k * PAGE, p->mem2d + (size_t)changed[k] * PAGE, PAGE);
    }
    for (int k = 0; k < nhd; ++k) {
        memcpy(mapped + at + (uint32_t)nchanged * PAGE + (uint32_t)k * HD2D_PAGE,
               p->hd2d + (size_t)hd_changed[k] * KHDAYS_FRAME_HD2D_PAGE_WORDS, HD2D_PAGE);
    }
    SDL_UnmapGPUTransferBuffer(device, upload);

    cmd = SDL_AcquireGPUCommandBuffer(device);
    if (cmd == NULL) {
        valid = 0;
        return 0;
    }
    if (!draw_images(cmd, p)) {
        SDL_CancelGPUCommandBuffer(cmd);
        valid = 0;
        return 0;
    }
    for (int i = 0; i < 2; ++i) {
        if (!khdays_sequence_gpu_draw(device, cmd, &p->information_images[i])) {
            SDL_CancelGPUCommandBuffer(cmd);
            valid = 0;
            return 0;
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (!khdays_sequence_gpu_draw(device, cmd, &p->minimap_images[i])) {
            SDL_CancelGPUCommandBuffer(cmd);
            valid = 0;
            return 0;
        }
    }
    for (int i = 0; i < 3; ++i)
        if (!khdays_sequence_gpu_draw(device, cmd, &p->notification_images[i])) {
            SDL_CancelGPUCommandBuffer(cmd);
            valid = 0;
            return 0;
        }
    if (one && !khdays_sequence_gpu_draw(device, cmd, &p->radar_image)) {
        SDL_CancelGPUCommandBuffer(cmd);
        valid = 0;
        return 0;
    }
    if (!khdays_sequence_gpu_draw(device, cmd, &p->mission_panel_image)) {
        SDL_CancelGPUCommandBuffer(cmd);
        valid = 0;
        return 0;
    }
    if (!khdays_sequence_gpu_draw(device, cmd, &p->obtained_image)) {
        SDL_CancelGPUCommandBuffer(cmd);
        valid = 0;
        return 0;
    }
    for (int i = 0; i < 3; ++i) {
        if (!khdays_sequence_gpu_draw(device, cmd, &p->party_images[i])) {
            SDL_CancelGPUCommandBuffer(cmd);
            valid = 0;
            return 0;
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (!khdays_sequence_gpu_draw(device, cmd, &p->portrait_images[i])) {
            SDL_CancelGPUCommandBuffer(cmd);
            valid = 0;
            return 0;
        }
    }
    for (int i = 0; i < 5; ++i) {
        if (!khdays_sequence_gpu_draw(device, cmd, &p->label_images[i])) {
            SDL_CancelGPUCommandBuffer(cmd);
            valid = 0;
            return 0;
        }
    }
    {
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src;
        SDL_GPUBufferRegion dst;
        src.transfer_buffer = upload;
        at = 0;
        for (int e = 0; e < 2; ++e) {
            src.offset = at;
            dst.buffer = desc[e];
            dst.offset = 0;
            dst.size = DESC_BYTES + element_bytes(p, e); /* the description, its palettes and its elements */
            SDL_UploadToGPUBuffer(copy, &src, &dst, true);
            at += DESC_BYTES + element_bytes(p, e);
        }
        if (has3d) {
            src.offset = at;
            dst.buffer = layer3d;
            dst.offset = 0;
            dst.size = KHDAYS_FRAME_PIXELS * 4;
            SDL_UploadToGPUBuffer(copy, &src, &dst, true);
            at += KHDAYS_FRAME_PIXELS * 4;
        }
        if (one != NULL) {
            if (shape_bytes != 0) {
                src.offset = at;
                dst.buffer = shape_buffer;
                dst.offset = 0;
                dst.size = shape_bytes;
                SDL_UploadToGPUBuffer(copy, &src, &dst, true);
            }
            at += shape_bytes;
            if (key_bytes != 0) {
                src.offset = at;
                dst.buffer = key_buffer;
                dst.offset = 0;
                dst.size = key_bytes;
                SDL_UploadToGPUBuffer(copy, &src, &dst, true);
            }
            at += key_bytes;
            if (piece_bytes != 0) {
                src.offset = at;
                dst.buffer = piece_buffer;
                dst.offset = 0;
                dst.size = piece_bytes;
                SDL_UploadToGPUBuffer(copy, &src, &dst, true);
            }
            at += piece_bytes;
            for (int i = 0; i < shop_count; ++i) {
                /* the shop's description, then its engine's palettes and elements (after that engine's own,
                 * not cycled again: the first part stays) */
                const int e = engine_on(p, shop_s[i]);
                src.offset = at;
                dst.buffer = shop_desc[shop_s[i]][shop_v[i]];
                dst.offset = 0;
                dst.size = KHDAYS_DESC_WORDS * 4u;
                SDL_UploadToGPUBuffer(copy, &src, &dst, true);
                src.offset = shop_tail_at[i] != 0 ? shop_tail_at[i] : engine_at[e] + KHDAYS_DESC_WORDS * 4u;
                dst.offset = KHDAYS_DESC_WORDS * 4u;
                dst.size = DESC_BYTES - KHDAYS_DESC_WORDS * 4u + element_bytes(p, e);
                SDL_UploadToGPUBuffer(copy, &src, &dst, false);
                at += KHDAYS_DESC_WORDS * 4u + (shop_tail_at[i] != 0 ? dst.size : 0u);
            }
        }
        for (int k = 0; k < nchanged; ++k) {
            /* the pages that changed, into the card's copy of the memory */
            uint32_t offset;
            const int a = area_of(changed[k], &offset);
            if (a < 0) {
                continue;
            }
            src.offset = at + (uint32_t)k * PAGE;
            dst.buffer = memory[a];
            dst.offset = offset;
            dst.size = PAGE;
            SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        }
        for (int k = 0; k < nhd; ++k) {
            /* the map pages that changed, after their area's memory */
            uint32_t offset;
            const int a = area_of(hd_changed[k], &offset);
            if (a < 0 || a > BOBJ) {
                continue;
            }
            src.offset = at + (uint32_t)nchanged * PAGE + (uint32_t)k * HD2D_PAGE;
            dst.buffer = memory[a];
            dst.offset = (uint32_t)area[a].pages * PAGE + offset / PAGE * HD2D_PAGE;
            dst.size = HD2D_PAGE;
            SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        }
        SDL_EndGPUCopyPass(copy);
    }
    /* the one-screen picture reads the screens only through its shapes (one_reads): without any (an HD picture
     * alone) they are not composed, but where kept whole (the capture) */
    OneReads reads;
    if (one != NULL) {
        one_reads(one, p->upper, screen_columns, &reads);
    }
    for (int e = 0; e < 2; ++e) {
        Compose2dParams cp;
        SDL_GPUStorageTextureReadWriteBinding io[7];
        SDL_GPUBuffer *in[8];
        SDL_GPUComputePass *pass;
        const int b = e == 1;
        const int se = e == 0 ? scale : scale_b; /* this engine's 2D scale (the 3D's engine: the upper setting's) */
        /* the parts composed, DS pixels: the whole screen, or on one screen what its shapes read (one_reads). Engine
         * A whole when it is shown whole, or its screen is kept as the capture (hold_capture) */
        int whole[1][4] = {{0, 0, screen_columns[e], KHDAYS_FRAME_H}};
        int (*parts)[4] = whole;
        int part_count = 1;
        if (one != NULL && !(e == 0 && (whole_a || p->capture)) && !whole_screens()) {
            if (reads.count[e] == 0) {
                continue; /* nothing of this screen shown */
            }
            if (reads.count[e] > 0) {
                parts = reads.rect[e];
                part_count = reads.count[e];
            }
        }
        {
            /* KHDAYS_PERF: how much of each screen is composed, said every 300 pictures */
            static int asked = -1, pictures[2], part_sum[2], sprite_sum[2], element_sum[2];
            static long dots[2];
            if (asked < 0) {
                asked = SDL_getenv("KHDAYS_PERF") != NULL;
            }
            if (asked) {
                for (int k = 0; k < part_count; ++k) {
                    dots[e] += (long)(parts[k][2] - parts[k][0]) * (parts[k][3] - parts[k][1]);
                }
                part_sum[e] += part_count;
                element_sum[e] += (int)p->elements[e].count;
                for (int i = 0; i < 128; ++i) {
                    sprite_sum[e] += (p->desc2d[e][KD_SPRITES + (uint32_t)i * KD_SPRITE_WORDS + KDS_SIZE] & KDS_SHOWN) != 0u;
                }
                if (++pictures[e] == 300) {
                    fprintf(stderr,
                            "host: engine %c composed %ld of %d dots a picture in %d parts at %dx (%s%s), %d sprites, "
                            "%d elements, flags %08x; a DS pixel at a time (fast 2D) in %d of 300 pictures%s\n",
                            e == 0 ? 'A' : 'B', dots[e] / 300, screen_columns[e] * KHDAYS_FRAME_H, part_sum[e] / 300,
                            se, one == NULL ? "two screens" : "one screen", e == 0 && whole_a ? ", whole" :
                            e == 0 && p->capture ? ", the capture" : "", sprite_sum[e] / 300, element_sum[e] / 300,
                            (unsigned)p->desc2d[e][KD_FLAGS], coarse_pictures[e],
                            !coarse_now() ? " (the setting is off)" : finer_than_ds(p) ? " (a mod's tiles now)" : "");
                    pictures[e] = part_sum[e] = sprite_sum[e] = element_sum[e] = coarse_pictures[e] = 0;
                    dots[e] = 0;
                }
            }
        }
        SDL_zero(cp);
        cp.scale = (uint32_t)se;
        cp.width = (uint32_t)(screen_columns[e] * se);
        cp.height = (uint32_t)(KHDAYS_FRAME_H * se);
        /* The one-screen picture's 2D (composed apart from its 3D) reads the 3D
         * drawn as wide as the picture, with the DS's 256 columns in its middle,
         * to know where the game's 3D is transparent (kd_split). */
        cp.source3d = e != 0 ? 0u : raster ? 2u : one != NULL && !whole_a ? 0u : has3d ? 1u : 0u;
        cp.offset3d = e == 0 && raster && one != NULL ? (uint32_t)(raster_columns - KHDAYS_FRAME_W) / 2u : 0u;
        cp.scale3d = e == 0 && raster ? (uint32_t)scale3d : (uint32_t)se;
        cp.width3d = e == 0 && raster ? (uint32_t)(raster_columns * scale3d) : cp.width;
        cp.height3d = e == 0 && raster ? (uint32_t)(KHDAYS_FRAME_H * scale3d) : cp.height;
        cp.smooth3d = (uint32_t)smooth3d;
        cp.hud3d = (uint32_t)(e == 0 && hud);
        cp.hud_width = (uint32_t)(raster_columns * se);
        cp.hud_height = (uint32_t)(KHDAYS_FRAME_H * se);
        if (e == 0 && raster) {
            const uint8_t *io3d = p->io3d;
            cp.disp3dcnt = p->disp3dcnt;
            cp.swap_params = p->list3d.swap_params;
            cp.fine = (uint32_t)khdays_raster3d_fine();
            cp.clear_color = io32(io3d, 0x50);
            cp.clear_depth = io32(io3d, 0x54);
            cp.fog_color = io32(io3d, 0x58);
            cp.fog_offset = io32(io3d, 0x5c);
            for (int i = 0; i < 4; ++i) {
                cp.edge_colors[i] = io32(io3d, 0x30 + 4u * (unsigned)i);
            }
            for (int i = 0; i < 8; ++i) {
                cp.fog_table[i] = io32(io3d, 0x60 + 4u * (unsigned)i);
            }
        }
        if (kept_screen(p, e, &cp, parts, part_count,
                        (one != NULL) | whole_a << 1 | (p->capture != 0) << 2 | finer_than_ds(p) << 3)) {
            continue; /* the screen as it was composed: nothing it is made of changed */
        }
        in[0] = desc[e];
        in[1] = memory[b ? BBG : ABG];
        in[2] = memory[b ? BOBJ : AOBJ];
        in[3] = memory[b ? BBGEXT : ABGEXT];
        in[4] = memory[b ? BOBJEXT : AOBJEXT];
        in[5] = memory[VRAM];
        in[6] = layer3d;
        in[7] = khdays_gpu_hd_buffer();
        SDL_zeroa(io);
        io[0].texture = e == 0 && raster ? color3d : dummy3d[0]; /* read only: the 3D pass's output, not cycled */
        io[1].texture = e == 0 && raster ? attr3d : dummy3d[1];
        io[2].texture = screen[e];
        io[2].cycle = true;
        io[3].texture = e == 0 && hud ? hud_color : dummy_hud[0]; /* read only */
        io[4].texture = e == 0 && hud ? hud_attr : dummy_hud[1];
        io[5].texture = layers1x[e]; /* read only */
        io[6].texture = pre2d[e];
        if (cpu_screen(cmd, p, e, &cp, parts, part_count, io)) {
            gpu_split(device, &cmd, e == 0 ? "cpu 2d A" : "cpu 2d B");
            continue;
        }
        cpu_shown[e] = NULL; /* (the card draws it) */
        if (e == 0 && !reference) { /* (the reference is drawn whole, and what is known of the screen as good after it) */
            empty_2d.ok = 0;
            cpu_kept[e].ok = 0; /* (told apart again when it is the CPU's again) */
        }
        if (!gpu_skip("layers")) {
            /* each layer's colour at each DS pixel, looked up once for the N x N output pixels */
            Layers2dParams lp;
            SDL_GPUStorageTextureReadWriteBinding lio[1];
            SDL_GPUComputePass *lpass;
            SDL_zero(lp);
            lp.rows = KHDAYS_FRAME_H;
            SDL_zeroa(lio);
            lio[0].texture = layers1x[e];
            lio[0].cycle = true;
            lpass = SDL_BeginGPUComputePass(cmd, lio, 1, NULL, 0);
            SDL_BindGPUComputePipeline(lpass, layers_pipeline);
            SDL_BindGPUComputeStorageBuffers(lpass, 0, in, 8);
            SDL_PushGPUComputeUniformData(cmd, 0, &lp, sizeof(lp));
            SDL_DispatchGPUCompute(lpass, KHDAYS_FRAME_W / 8, KHDAYS_FRAME_H / 8, 1);
            SDL_EndGPUComputePass(lpass);
            gpu_split(device, &cmd, e == 0 ? "layers A" : "layers B");
            if (settle_2d && SDL_getenv("KHDAYS_GPU_TIME") == NULL) {
                /* (settle_2d) the card idle first; then the uploads and this pass handed to it */
                bool sent;
                if (!SDL_WaitForGPUIdle(device)) {
                    SDL_CancelGPUCommandBuffer(cmd);
                    valid = 0;
                    return 0; /* (SDL's error says why) */
                }
                sent = SDL_SubmitGPUCommandBuffer(cmd);
                cmd = SDL_AcquireGPUCommandBuffer(device);
                if (!sent || cmd == NULL) {
                    if (cmd != NULL) {
                        SDL_CancelGPUCommandBuffer(cmd);
                    }
                    valid = 0;
                    return 0; /* (SDL's error says why) */
                }
            }
            cp.layers1x_rows = KHDAYS_FRAME_H;
        }
        /* A weaker card's one-screen sources, and its screens without the 3D in them (a menu's two screens)
         * (khdays_gfx_render_set_coarse_2d): a thread a DS pixel, its colour
         * given to its N x N output pixels, so the card composes a quarter of the pixels at 2x. The DS's own
         * graphics are the same at all of them; what is finer than a DS pixel is an element drawn finer than its
         * rectangle (the port's own text), whose tiles are composed at each output pixel (fine_parts), and the
         * 3D's edge where it crosses a HUD piece, which is lost. The Tab A9+'s field (Adreno 619, 2x): 47 ms a
         * picture composed at each output pixel, 22 ms so. Not a frame with a mod's finer tiles (finer_than_ds),
         * nor a screen kept whole (the capture, KHDAYS_GFX=check). KHDAYS_GPU_SKIP=coarse composes each output
         * pixel, to measure. Decided before the DS-sized pass below, which it replaces: that pass still starts a
         * thread at every output pixel, and from 3x up it was always the one taken -- the setting did nothing
         * there (the Thor at 5x: the same 42 pictures a second with it on or off). */
        /* The 2D a DS dot at a time (sparse_now): the DS-sized pass gives each dot a verdict, spread2d.hlsl writes
         * the texels of the dots alike at every place in them (and those the one-screen picture leaves to the 3D)
         * and lists the rest, and the composition then runs only at the listed dots' texels. Exact: the listed
         * texels are composed as before, the others are given what the composition would give them. Not past the
         * verdicts' columns, below 3x (the Air Mini's Mali at 2x: 49 pictures a second so, 54 with Fast 2D; at 3x
         * 32 so, 27 with Fast 2D, 26 composed at each texel), for a screen that shows the 3D from its 1x copy (most
         * of its dots would be listed: spread2d.hlsl reads the card's 3D at each texel, SPREAD_SOLID; the one-screen
         * picture's source is split from the 3D and has none), nor for the check, nor for the picture
         * KHDAYS_GFX=savings draws again to compare (`reference`): that one is composed at each texel. A screen with
         * the card's 3D in it (engine A's in the field, widescreen too): only the dots whose 2D is finer than a DS
         * pixel are composed at each texel, the others get the 3D put among their 2D (PRE_OVER3D). Before, on a UHD
         * 770 at 3840x2160 (11x), a mission's fight on one screen: engine A's 2D 49 ms a picture, every texel
         * composed. */
        const int split = one != NULL && !(e == 0 && whole_a);
        const int sparse = sparse_now() && (se >= PRE_SCALE_MIN || (sparse_2d == 2 && se > 1)) &&
                           screen_columns[e] <= PRE_COLUMNS &&
                           (cp.source3d == 0u || split ||
                            (cp.source3d == 2u && e == 0 && raster && !gpu_skip("over3d"))) &&
                           !checked_whole() && !reference && !gpu_skip("sparse");
        SDL_GPUComputePipeline *const sparse_pipeline = sparse ? sparse_for(sent_wide[e], sent_flags[e]) : NULL;
        if (sparse_pipeline != NULL) {
            Spread2dParams sp;
            SDL_GPUStorageTextureReadWriteBinding sio[6];
            SDL_GPUStorageBufferReadWriteBinding sbuf;
            SDL_GPUComputePass *spass;
            /* the verdicts (pre_mode 1): a thread a DS dot */
            io[6].cycle = true;
            cp.pre_mode = 1u;
            pass = SDL_BeginGPUComputePass(cmd, io, 7, NULL, 0);
            SDL_BindGPUComputePipeline(pass, sparse_pipeline);
            SDL_BindGPUComputeStorageBuffers(pass, 0, in, 8);
            for (int k = 0; k < part_count; ++k) {
                cp.origin_x = (uint32_t)parts[k][0];
                cp.origin_y = (uint32_t)parts[k][1];
                compose_params(cmd, &cp);
                SDL_DispatchGPUCompute(pass, (uint32_t)(parts[k][2] - parts[k][0] + 7) / 8,
                                       (uint32_t)(parts[k][3] - parts[k][1] + 7) / 8, 1);
            }
            SDL_EndGPUComputePass(pass);
            gpu_split(device, &cmd, e == 0 ? "pre A" : "pre B");
            /* the list emptied, then the dots spread or listed (each part's texels) */
            SDL_zeroa(sio);
            sio[0].texture = pre2d[e];
            sio[1].texture = screen[e];
            sio[2].texture = io[0].texture; /* the 3D's targets and the HUD's apart (or the dummies), read only */
            sio[3].texture = io[1].texture;
            sio[4].texture = io[3].texture;
            sio[5].texture = io[4].texture;
            SDL_zero(sbuf);
            sbuf.buffer = spread_groups[e];
            SDL_zero(sp);
            static int perf = -1, spread_pictures[2];
            if (perf < 0) {
                perf = SDL_getenv("KHDAYS_PERF") != NULL;
            }
            sp.flags = SPREAD_RESET | (perf ? SPREAD_STATS : 0u);
            spass = SDL_BeginGPUComputePass(cmd, sio, 6, &sbuf, 1);
            SDL_BindGPUComputePipeline(spass, spread_pipeline);
            compose_params(cmd, &cp);
            SDL_PushGPUComputeUniformData(cmd, 1, &sp, sizeof(sp));
            SDL_DispatchGPUCompute(spass, 64, 2, 1); /* a thread a word of the dots' flags (SPREAD_FLAG_WORDS) */
            SDL_EndGPUComputePass(spass);
            sp.flags = ((sent_flags[e] & KDF_SPLIT) != 0u ? SPREAD_SPLIT : 0u) |
                       ((sent_flags[e] & KDF_FINE) != 0u ? SPREAD_FINE : 0u) | (perf ? SPREAD_STATS : 0u) |
                       (gpu_skip("spreadall") ? SPREAD_ALL : 0u);
            /* the 3D read at each texel where only it lies over the backdrop, as compose2d.hlsl reads it there
             * (raster3d_at.hlsli: the card's 3D, at any scale) */
            if (e == 0 && raster && cp.source3d == 2u) {
                const uint32_t bd = p->desc2d[e][KD_BACKDROP] & 0x7fffu;
                sp.flags |= SPREAD_SOLID;
                sp.hofs3d = p->desc2d[e][KD_HOFS3D];
                sp.desc_flags = sent_flags[e];
                sp.desc_blend = sent_blend[e];
                sp.desc_coef = sent_coef[e];
                sp.desc_master = sent_master[e];
                sp.desc_wide = sent_wide[e];
                /* compose.h kd_fine */
                for (uint32_t n = 0; n < 3; ++n) {
                    const uint32_t c = (bd >> (5u * n)) & 31u;
                    sp.backdrop8 |= ((c << 3) | (c >> 2)) << (8u * n);
                }
            }
            spass = SDL_BeginGPUComputePass(cmd, sio, 6, &sbuf, 1);
            SDL_BindGPUComputePipeline(spass, spread_pipeline);
            compose_params(cmd, &cp);
            for (int k = 0; k < part_count && !gpu_skip("spread"); ++k) {
                sp.origin_x = (uint32_t)parts[k][0];
                sp.origin_y = (uint32_t)parts[k][1];
                sp.dots_w = (uint32_t)SDL_min(parts[k][2], screen_columns[e]);
                sp.dots_h = (uint32_t)SDL_min(parts[k][3], KHDAYS_FRAME_H);
                SDL_PushGPUComputeUniformData(cmd, 1, &sp, sizeof(sp));
                SDL_DispatchGPUCompute(spass, ((uint32_t)(parts[k][2] - parts[k][0]) * (uint32_t)se + 7) / 8,
                                       ((uint32_t)(parts[k][3] - parts[k][1]) * (uint32_t)se + 7) / 8, 1);
            }
            SDL_EndGPUComputePass(spass);
            gpu_split(device, &cmd, e == 0 ? "spread A" : "spread B");
            if (list_flush) {
                const bool sent = SDL_SubmitGPUCommandBuffer(cmd);
                cmd = SDL_AcquireGPUCommandBuffer(device);
                if (!sent || cmd == NULL) {
                    if (cmd != NULL) {
                        SDL_CancelGPUCommandBuffer(cmd);
                    }
                    valid = 0;
                    return 0; /* (SDL's error says why) */
                }
            }
            /* the listed dots' texels, composed */
            io[2].cycle = false;
            io[6].cycle = false;
            cp.pre_mode = 2u;
            cp.list = 1u;
            cp.origin_x = cp.origin_y = 0u;
            pass = SDL_BeginGPUComputePass(cmd, io, 7, NULL, 0);
            SDL_BindGPUComputePipeline(pass, sparse_pipeline);
            SDL_BindGPUComputeStorageBuffers(pass, 0, in, 8);
            compose_params(cmd, &cp);
            if (!gpu_skip(e == 0 ? "2da" : "2db")) {
                SDL_DispatchGPUComputeIndirect(pass, spread_groups[e], 0);
            }
            SDL_EndGPUComputePass(pass);
            gpu_split(device, &cmd, e == 0 ? "2d A" : "2d B");
            if (perf && ++spread_pictures[e] % 300 == 0 && !spread_report(e, &cmd)) {
                if (cmd != NULL) {
                    SDL_CancelGPUCommandBuffer(cmd);
                }
                valid = 0;
                return 0; /* (SDL's error says why) */
            }
            continue;
        }
        static FineParts fine;
        int coarse = coarse_now() && (one != NULL || cp.source3d == 0u) && se > 1 &&
                     !(e == 0 && (whole_a || p->capture)) && !checked_whole() && !finer_than_ds(p) && !reference &&
                     !gpu_skip("coarse");
        if (coarse) {
            fine_parts(p, e, one != NULL && !(e == 0 && whole_a), parts, part_count, screen_columns[e], &fine);
            coarse = fine.count[0] >= 0;
        }
        coarse_pictures[e] += coarse;
        ++composed_total;
        coarse_total += coarse != 0;
        if (!coarse && se >= PRE_SCALE_MIN && cp.source3d == 0u && screen_columns[e] <= PRE_COLUMNS &&
            !reference && !gpu_skip("pre")) {
            /* each DS pixel once: whether its N x N output pixels are all alike. Not for an engine that reads the
             * 3D: its pixels are seldom alike, and the pass cost the TCL's Mali 2.5 ms for nothing (2026-11-05) */
            io[6].cycle = true;
            cp.pre_mode = 1u;
            pass = SDL_BeginGPUComputePass(cmd, io, 7, NULL, 0);
            SDL_BindGPUComputePipeline(pass, compose_engine[e]);
            SDL_BindGPUComputeStorageBuffers(pass, 0, in, 8);
            for (int k = 0; k < part_count; ++k) {
                cp.origin_x = (uint32_t)parts[k][0];
                cp.origin_y = (uint32_t)parts[k][1];
                compose_params(cmd, &cp);
                SDL_DispatchGPUCompute(pass, (uint32_t)(parts[k][2] - parts[k][0] + 7) / 8,
                                       (uint32_t)(parts[k][3] - parts[k][1] + 7) / 8, 1);
            }
            SDL_EndGPUComputePass(pass);
            gpu_split(device, &cmd, e == 0 ? "pre A" : "pre B");
            io[2].cycle = false; /* the screen the pass above bound: not made anew for the composition */
            io[6].cycle = false;
            cp.pre_mode = 2u;
        }
        pass = SDL_BeginGPUComputePass(cmd, io, 7, NULL, 0);
        SDL_BindGPUComputePipeline(pass, compose_engine[e]);
        SDL_BindGPUComputeStorageBuffers(pass, 0, in, 8);
        for (int set = coarse ? 0 : 1; set < 2 && !gpu_skip(e == 0 ? "2da" : "2db"); ++set) {
            /* each part in the same pass: the screen made anew (cycled) once, at its start; no texel twice */
            int (*const rects)[4] = coarse ? fine.rect[set] : parts;
            const int count = coarse ? fine.count[set] : part_count;
            const uint32_t per = coarse && set == 0 ? 1u : cp.scale;
            const uint32_t pre_mode = cp.pre_mode;
            if (coarse && set == 0) {
                cp.pre_mode = 3u;
            }
            for (int k = 0; k < count; ++k) {
                cp.origin_x = (uint32_t)rects[k][0];
                cp.origin_y = (uint32_t)rects[k][1];
                compose_params(cmd, &cp);
                SDL_DispatchGPUCompute(pass, ((uint32_t)(rects[k][2] - rects[k][0]) * per + 7) / 8,
                                       ((uint32_t)(rects[k][3] - rects[k][1]) * per + 7) / 8,
                                       1); /* the shader skips pixels past the edge */
            }
            cp.pre_mode = pre_mode;
        }
        SDL_EndGPUComputePass(pass);
        gpu_split(device, &cmd, e == 0 ? "2d A" : "2d B");
    }
    rows_drawn = 0;
    if (rows_count > 0 && p->upper == 0 && one == NULL) {
        /* the lower screen's (engine B's) rows asked for, apart from the DS's own */
        Compose2dParams cp;
        SDL_GPUStorageTextureReadWriteBinding io[7];
        SDL_GPUBuffer *in[8];
        SDL_GPUComputePass *pass;
        if (rows_texture == NULL || rows_scale != scale_b) {
            if (rows_texture != NULL) {
                SDL_ReleaseGPUTexture(device, rows_texture);
            }
            rows_texture = make_texture(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE,
                                        KHDAYS_FRAME_W * scale_b, KHDAYS_ROWS_MAX * scale_b);
            rows_scale = scale_b;
        }
        if (rows_texture != NULL) {
            SDL_zero(cp);
            cp.scale = (uint32_t)scale_b;
            cp.width = (uint32_t)(KHDAYS_FRAME_W * scale_b);
            cp.height = (uint32_t)(rows_count * scale_b);
            cp.row0 = (uint32_t)rows_row0;
            cp.layers_off = rows_off;
            in[0] = desc[1];
            in[1] = memory[BBG];
            in[2] = memory[BOBJ];
            in[3] = memory[BBGEXT];
            in[4] = memory[BOBJEXT];
            in[5] = memory[VRAM];
            in[6] = layer3d;
            in[7] = khdays_gpu_hd_buffer();
            SDL_zeroa(io);
            io[0].texture = dummy3d[0];
            io[1].texture = dummy3d[1];
            io[2].texture = rows_texture;
            io[2].cycle = true;
            io[3].texture = dummy_hud[0];
            io[4].texture = dummy_hud[1];
            io[5].texture = layers1x[1]; /* (bound for the pipeline; no rows of it are read: layers1x_rows 0) */
            io[6].texture = pre2d[1];   /* (bound for the pipeline; not read: pre_mode 0) */
            pass = SDL_BeginGPUComputePass(cmd, io, 7, NULL, 0);
            SDL_BindGPUComputePipeline(pass, compose_engine[1]);
            SDL_BindGPUComputeStorageBuffers(pass, 0, in, 8);
            compose_params(cmd, &cp);
            if (!gpu_skip("rows"))
                SDL_DispatchGPUCompute(pass, (cp.width + 7) / 8, (cp.height + 7) / 8, 1);
            SDL_EndGPUComputePass(pass);
            gpu_split(device, &cmd, "rows");
            rows_drawn = 1;
        }
    }
    if (shop_count != 0) {
        /* the Moogle Shop's screens wanted, each from its own description (no 3D); those not wanted now are
         * none until wanted again */
        if (++shop_pictures == 0) {
            shop_pictures = 1;
        }
        SDL_zeroa(shop_made);
    }
    for (int i = 0; i < shop_count; ++i) {
        const int s = shop_s[i], v = shop_v[i], b = engine_on(p, s) == 1;
        Compose2dParams cp;
        SDL_GPUStorageTextureReadWriteBinding io[7];
        SDL_GPUBuffer *in[8];
        SDL_GPUComputePass *pass;
        SDL_zero(cp);
        cp.scale = (uint32_t)shop_scale;
        cp.width = (uint32_t)(KHDAYS_FRAME_W * shop_scale);
        cp.height = (uint32_t)(KHDAYS_FRAME_H * shop_scale);
        cp.scale3d = cp.scale; /* no 3D drawn on the card in them */
        cp.width3d = cp.width;
        cp.height3d = cp.height;
        /* its 3D at 1x, as two screens have it without the 3D drawn (engine A's) */
        cp.source3d = v == KHDAYS_SHOP_NORMAL && one->shop_with3d[s] && !b && has3d ? 1u : 0u;
        in[0] = shop_desc[s][v];
        in[1] = memory[b ? BBG : ABG];
        in[2] = memory[b ? BOBJ : AOBJ];
        in[3] = memory[b ? BBGEXT : ABGEXT];
        in[4] = memory[b ? BOBJEXT : AOBJEXT];
        in[5] = memory[VRAM];
        in[6] = layer3d;
        in[7] = khdays_gpu_hd_buffer();
        SDL_zeroa(io);
        io[0].texture = dummy3d[0];
        io[1].texture = dummy3d[1];
        io[2].texture = shop_screen[s][v];
        io[2].cycle = true;
        io[3].texture = dummy_hud[0];
        io[4].texture = dummy_hud[1];
        io[5].texture = layers1x[b]; /* (bound for the pipeline; no rows of it are read: layers1x_rows 0) */
        io[6].texture = pre2d[b];   /* (bound for the pipeline; not read: pre_mode 0) */
        pass = SDL_BeginGPUComputePass(cmd, io, 7, NULL, 0);
        SDL_BindGPUComputePipeline(pass, compose_for(0, 0)); /* a shop's description: not split, not wide */
        SDL_BindGPUComputeStorageBuffers(pass, 0, in, 8);
        compose_params(cmd, &cp);
        SDL_DispatchGPUCompute(pass, (cp.width + 7) / 8, (cp.height + 7) / 8, 1);
        SDL_EndGPUComputePass(pass);
        shop_made[s][v] = shop_pictures;
    }
    if (one != NULL) {
        /* the one-screen picture, from both screens and the 3D (onescreen.hlsl) */
        OneScreenParams op;
        SDL_GPUStorageTextureReadWriteBinding io[8];
        SDL_GPUBuffer *in[4];
        SDL_GPUTexture *backdrop = backdrop_on_card(cmd, one);
        SDL_GPUTexture *behind = NULL; /* the backdrop, when it has the picture's own texels */
        SDL_GPUComputePass *pass;
        const int upper = p->upper; /* the engine on the upper screen */
        const uint32_t *desc_upper = p->desc2d[upper], *desc_lower = p->desc2d[!upper];
        const uint32_t bd = one->frame == (int)KOS_UPPER ? desc_upper[KD_BACKDROP] : desc_lower[KD_BACKDROP];
        SDL_zero(op);
        op.scale = (uint32_t)scale;
        /* each source's own scale (onescreen.hlsl source_at), in binding order: the upper screen's engine, then
         * the lower's */
        op.source_scales = (uint32_t)(p->upper == 0 ? scale : scale_b) | (uint32_t)(p->upper == 0 ? scale_b : scale)
                                                                                 << 16;
        op.width = (uint32_t)(one->columns * scale);
        op.height = (uint32_t)(KHDAYS_FRAME_H * scale);
        op.has3d = (uint32_t)(raster != 0);
        op.scale3d = raster ? (uint32_t)scale3d : (uint32_t)scale;
        op.width3d = raster ? (uint32_t)(one->columns * scale3d) : op.width;
        op.height3d = raster ? (uint32_t)(KHDAYS_FRAME_H * scale3d) : op.height;
        op.smooth3d = (uint32_t)smooth3d;
        op.hud3d = (uint32_t)hud;
        if (raster) {
            const uint8_t *io3d = p->io3d;
            op.disp3dcnt = p->disp3dcnt;
            op.swap_params = p->list3d.swap_params;
            op.fine = (uint32_t)khdays_raster3d_fine();
            op.clear_color = io32(io3d, 0x50);
            op.clear_depth = io32(io3d, 0x54);
            op.fog_color = io32(io3d, 0x58);
            op.fog_offset = io32(io3d, 0x5c);
            for (int i = 0; i < 4; ++i) {
                op.edge_colors[i] = io32(io3d, 0x30 + 4u * (unsigned)i);
            }
            for (int i = 0; i < 8; ++i) {
                op.fog_table[i] = io32(io3d, 0x60 + 4u * (unsigned)i);
            }
        }
        op.shape_count = (uint32_t)one->shape_count;
        op.frame = (uint32_t)one->frame;
        op.rule = (uint32_t)one->rule;
        op.masters = (desc_upper[KD_MASTER] & 0xffffu) | (desc_lower[KD_MASTER] & 0xffffu) << 16;
        {
            /* the backdrop colour (BGR555) widened to 8-bit channels, as kd_fine does */
            const uint32_t r = bd & 31u, g = (bd >> 5) & 31u, b = (bd >> 10) & 31u;
            op.backdrop = ((r << 3) | (r >> 2)) | ((g << 3) | (g >> 2)) << 8 | ((b << 3) | (b >> 2)) << 16;
        }
        op.a_upper = upper == 0 ? 1u : 0u;
        op.hide3d = one->hide3d_all ? 1u : 0u;
        if (backdrop != no_backdrop) {
            /* covering the picture (or inside it: backdrop_fit), its aspect kept, held at its
             * anchor; an animated picture's pieces on its ground, from the atlas */
            const int pw = one->picture_w > 0 ? one->picture_w : one->backdrop_w;
            const int ph = one->picture_h > 0 ? one->picture_h : one->backdrop_h;
            const float sw = (float)op.width / (float)pw, sh = (float)op.height / (float)ph;
            const float s = (sw > sh) != (one->backdrop_fit != 0) ? sw : sh;
            op.backdrop_w = (uint32_t)one->backdrop_w;
            op.backdrop_h = (uint32_t)one->backdrop_h;
            op.backdrop_scale = s;
            op.backdrop_x = ((float)op.width - (float)pw * s) * one->backdrop_ax;
            op.backdrop_y = ((float)op.height - (float)ph * s) * one->backdrop_ay;
            if (one->animated) {
                op.animated = 1u;
                op.piece_count = (uint32_t)one->piece_count;
                op.backdrop = one->ground & 0xffffffu;
                if (binned) {
                    op.bin_tile = BIN_TILE;
                    op.bin_tiles_x = bin_tiles_x;
                    op.bin_tiles_y = bin_tiles_y;
                }
                if (pieces_as_quads(one)) {
                    backdrop = quads_behind(cmd, one, backdrop, &op);
                    behind = op.animated == 0u ? backdrop : NULL;
                    gpu_split(device, &cmd, "pieces");
                }
            }
        }
        in[0] = shape_buffer;
        in[1] = key_buffer;
        in[2] = piece_buffer;
        in[3] = khdays_gpu_hd_buffer();
        SDL_zeroa(io);
        io[0].texture = raster ? color3d : dummy3d[0];
        io[1].texture = raster ? attr3d : dummy3d[1];
        io[2].texture = screen[upper];
        io[3].texture = screen[!upper];
        io[4].texture = picture;
        io[4].cycle = true;
        io[5].texture = backdrop; /* read only */
        io[6].texture = hud ? hud_color : dummy_hud[0];
        io[7].texture = hud ? hud_attr : dummy_hud[1];
        static OneCovers covers;
        int bare = 0;
        pass = SDL_BeginGPUComputePass(cmd, io, 8, NULL, 0);
        if (!gpu_skip("one")) {
            /* the texels a shape can reach, then the rest without the shapes (one_covers): no texel twice.
             * KHDAYS_GPU_SKIP=tiles draws the picture in one piece, to measure */
            const uint32_t shape_count = op.shape_count;
            /* engine A's 2D apart from its 3D is nothing where only the 3D shows, unless that is translucent
             * (kt_colour): never over an opaque rear plane, the DS's blending keeping the larger alpha */
            const int empty =
                empty_2d.ok && raster && !gpu_skip("empty") &&
                (sent_flags[0] & KDF_SPLIT) != 0u && /* (upload_desc's: the package's does not say) */
                only3d_reads(op.disp3dcnt, op.hud3d, op.scale, op.scale3d, op.smooth3d) &&
                (khdays_gfx_only3d_blends(p->desc2d[0]) == 0u ||
                 (((op.clear_color >> 16) & 31u) == 31u && (op.disp3dcnt & 0x4008u) == 8u));
            one_covers(one, scale, (int)op.width, (int)op.height, upper, empty, &covers);
            if (covers.count[0] < 0 || !partial_2d || reference || gpu_skip("tiles")) {
                covers.count[0] = 1;
                covers.count[1] = 0;
                covers.rect[0][0][0] = covers.rect[0][0][1] = 0;
                covers.rect[0][0][2] = (int)op.width;
                covers.rect[0][0][3] = (int)op.height;
                covers.reach[0][0] = ~(uint64_t)0;
            }
            {
                /* KHDAYS_PERF: how much of the picture's shapes are looked at for, every 300 pictures */
                static int asked = -1, pictures;
                if (asked < 0) {
                    asked = SDL_getenv("KHDAYS_PERF") != NULL;
                }
                if (asked && !reference && ++pictures == 300) {
                    long texels = 0;
                    for (int k = 0; k < covers.count[0]; ++k) {
                        const int *r = covers.rect[0][k];
                        texels += (long)(r[2] - r[0]) * (r[3] - r[1]);
                    }
                    fprintf(stderr,
                            "host: the one-screen picture's shapes looked at for %ld of %ld texels in %d parts, the rest "
                            "in %d%s\n",
                            texels, (long)op.width * (long)op.height, covers.count[0], covers.count[1],
                            empty ? " (what is empty of the 2D left out)" : "");
                    pictures = 0;
                }
            }
            /* the rest where only the 3D is (nothing behind it but a picture as large, no brightness by halves): a pass
             * of its own, below */
            bare = raster && (backdrop == no_backdrop || (behind != NULL && only3d_behind != NULL)) && !one->hide3d_all && one->rule != (int)KOB_HALVES &&
                           only3d_reads(op.disp3dcnt, op.hud3d, op.scale, op.scale3d, op.smooth3d)
                       ? covers.count[1]
                       : 0;
            for (int set = 0; set < (bare > 0 ? 1 : 2); ++set) {
                if (covers.count[set] == 0) {
                    continue;
                }
                SDL_BindGPUComputePipeline(pass, set == 1 && onescreen_plain != NULL ? onescreen_plain : onescreen);
                SDL_BindGPUComputeStorageBuffers(pass, 0, in, 4);
                op.shape_count = set == 1 ? 0u : shape_count;
                for (int k = 0; k < covers.count[set]; ++k) {
                    const int *r = covers.rect[set][k];
                    op.reach_low = (uint32_t)covers.reach[set][k];
                    op.reach_high = (uint32_t)(covers.reach[set][k] >> 32);
                    op.origin_x = (uint32_t)r[0];
                    op.origin_y = (uint32_t)r[1];
                    SDL_PushGPUComputeUniformData(cmd, 0, &op, sizeof(op));
                    SDL_DispatchGPUCompute(pass, (uint32_t)(r[2] - r[0] + 7) / 8, (uint32_t)(r[3] - r[1] + 7) / 8, 1);
                }
            }
        }
        SDL_EndGPUComputePass(pass);
        if (bare > 0) {
            /* ko_pixel's brightness where no shape is: the rule's screen's */
            const uint32_t high = op.masters & 0xffffu, low = op.masters >> 16;
            const uint32_t master = op.rule == KOB_UPPER   ? high
                                    : op.rule == KOB_LOWER ? low
                                    : op.rule == KOB_OWN   ? 0u
                                    : (low >> 14 & 3u) == 2u ? low
                                                             : high;
            Only3dParams tp;
            for (int k = 0; k < bare; ++k) {
                covers.rect[1][k][2] = SDL_min(covers.rect[1][k][2], (int)op.width);
                covers.rect[1][k][3] = SDL_min(covers.rect[1][k][3], (int)op.height);
            }
            SDL_zero(tp);
            tp.shrink = op.scale / op.scale3d;
            tp.form = KT_PICTURE;
            tp.fine = op.fine;
            tp.under = op.backdrop;
            tp.master = (master & 0xc000u) | SDL_min(master & 31u, 16u);
            draw_only3d(cmd, picture, false, color3d, behind, &tp, covers.rect[1], bare);
        }
        gpu_split(device, &cmd, "one");
    }
    if (blend) {
        if (one != NULL) {
            take_capture(cmd, p, &plan, picture, picture_w, picture_h);
        } else {
            take_capture(cmd, p, &plan, screen[0], screen_columns[0] * scale, KHDAYS_FRAME_H * scale);
        }
    }
    /* what is shown, shrunk to the size shown (the picture on one screen, else the screens) */
    picture_shrunk = screens_shrunk[0] = screens_shrunk[1] = 0;
    if (shown > 0.0f && shrinker != NULL) {
        if (one != NULL) {
            picture_shrunk = shrink(cmd, picture, picture_w, picture_h, picture_columns, &shrunk_picture);
        } else {
            for (int e = 0; e < 2; ++e) {
                screens_shrunk[e] = shrink(cmd, screen[e], screen_columns[e] * screen_scale[e],
                                           KHDAYS_FRAME_H * screen_scale[e], screen_columns[e], &shrunk_screen[e]);
            }
        }
    }
    if (!gpu_submit_timed(device, cmd, "2d")) {
        valid = 0;
        return 0;
    }
    quads_drawn = 0;
    return 1;
}

int khdays_gfx_render_draw(const KhdaysFramePackage *p, int scale, int scale_b, int scale3d, int raster)
{
    return draw(p, scale, scale_b, scale3d, raster, NULL);
}

int khdays_gfx_render_draw_one(const KhdaysFramePackage *p, int scale, int scale_b, int scale3d, int raster,
                               const KhdaysOneScreenDraw *one)
{
    if (device != NULL && !raster && khdays_gfx_render_draws_quads(p, one)) {
        if (draw_quads(p, scale, one)) {
            return 1;
        }
        if (shown > 0.0f) {
            /* refused: worked out at the scale gpu_present.c gives a picture alone, not the DS screens' */
            scale = scale_b = scale3d = SDL_max((int)SDL_ceilf(shown - 0.01f), 1);
        }
    }
    return draw(p, scale, scale_b, scale3d, raster, one);
}

int khdays_gfx_render_drew_quads(void)
{
    return quads_drawn;
}

void khdays_gfx_render_set_smooth_3d(int on)
{
    smooth3d = on != 0;
}

SDL_Texture *khdays_gfx_render_picture(SDL_Renderer *renderer, int *columns)
{
    if (quads_drawn) {
        int w, h;
        SDL_GPUTexture *const texture = khdays_gpu_pieces_texture(0, &w, &h);
        *columns = quads_columns;
        if (quads_wrapped != NULL && (quads_of != texture || quads_wrapped->w != w || quads_wrapped->h != h)) {
            SDL_DestroyTexture(quads_wrapped);
            quads_wrapped = NULL;
        }
        quads_of = texture;
        return texture != NULL ? wrap(renderer, texture, w, h, &quads_wrapped, &quads_for) : NULL;
    }
    *columns = picture_columns;
    if (picture == NULL) {
        return NULL;
    }
    if (picture_shrunk) {
        return wrap(renderer, shrunk_picture.texture, shrunk_picture.w, shrunk_picture.h, &shrunk_picture.wrapped,
                    &shrunk_picture.wrapped_for);
    }
    return wrap(renderer, picture, picture_w, picture_h, &picture_wrapped, &picture_for);
}

SDL_Texture *khdays_gfx_render_texture(SDL_Renderer *renderer, int engine)
{
    if (screen[engine] == NULL) {
        return NULL;
    }
    if (screens_shrunk[engine]) {
        Shrunk *s = &shrunk_screen[engine];
        return wrap(renderer, s->texture, s->w, s->h, &s->wrapped, &s->wrapped_for);
    }
    return wrap(renderer, screen[engine], screen_columns[engine] * screen_scale[engine],
                KHDAYS_FRAME_H * screen_scale[engine],
                &wrapped[engine], &wrapped_for[engine]);
}

void khdays_gfx_render_set_lower_rows(int row0, int rows, uint32_t layers_off)
{
    rows_row0 = row0;
    rows_count = rows < 0 ? 0 : rows > KHDAYS_ROWS_MAX ? KHDAYS_ROWS_MAX : rows;
    rows_off = layers_off;
}

SDL_GPUTexture *khdays_gfx_render_lower_rows(int *row0, int *rows, int *scale)
{
    if (!rows_drawn || rows_texture == NULL) {
        return NULL;
    }
    *row0 = rows_row0;
    *rows = rows_count;
    *scale = rows_scale;
    return rows_texture;
}

SDL_Texture *khdays_gfx_render_shop(SDL_Renderer *renderer, int lower, int variant, int *scale, unsigned *made)
{
    if (lower < 0 || lower > 1 || variant < 0 || variant >= KHDAYS_SHOP_VARIANTS ||
        shop_screen[lower][variant] == NULL || shop_made[lower][variant] == 0) {
        return NULL;
    }
    *scale = shop_scale;
    *made = shop_made[lower][variant];
    return wrap(renderer, shop_screen[lower][variant], KHDAYS_FRAME_W * shop_scale, KHDAYS_FRAME_H * shop_scale,
                &shop_wrapped[lower][variant], &shop_wrapped_for[lower][variant]);
}

int khdays_gfx_render_shop_made(int lower, int variant)
{
    return lower >= 0 && lower <= 1 && variant >= 0 && variant < KHDAYS_SHOP_VARIANTS &&
           shop_screen[lower][variant] != NULL && shop_made[lower][variant] != 0;
}

int khdays_gfx_render_columns(int engine)
{
    return screen_columns[engine];
}

int khdays_gfx_render_captured_shown(void)
{
    /* engine B is on the screen engine A was on in the previous package (the upper when A is on the lower) */
    return capture_copy_shown() != NULL;
}

SDL_Texture *khdays_gfx_render_captured(SDL_Renderer *renderer, int *columns)
{
    CaptureCopy *k = capture_copy_shown();
    if (k == NULL) {
        return NULL;
    }
    *columns = k->columns;
    return wrap(renderer, k->texture, k->w, k->h, &k->wrapped, &k->wrapped_for);
}

uint32_t *khdays_gfx_render_read(int engine, int *width, int *height)
{
    /* as shown: shrunk to the size shown */
    SDL_GPUTexture *texture;
    int w, h;
    if (engine == 3) {
        const CaptureCopy *k = capture_copy_shown();
        if (k == NULL) {
            return NULL;
        }
        texture = k->texture;
        w = k->w;
        h = k->h;
    } else if (engine == 2 && quads_drawn) {
        texture = khdays_gpu_pieces_texture(0, &w, &h);
    } else if (engine == 2) {
        texture = picture_shrunk ? shrunk_picture.texture : picture;
        w = picture_shrunk ? shrunk_picture.w : picture_w;
        h = picture_shrunk ? shrunk_picture.h : picture_h;
    } else {
        const int e = engine == 1 ? 1 : 0;
        texture = screens_shrunk[e] ? shrunk_screen[e].texture : screen[e];
        w = screens_shrunk[e] ? shrunk_screen[e].w : screen_columns[e] * screen_scale[e];
        h = screens_shrunk[e] ? shrunk_screen[e].h : KHDAYS_FRAME_H * screen_scale[e];
    }
    const Uint32 bytes = (Uint32)(w * h * 4);
    SDL_GPUTransferBufferCreateInfo info;
    SDL_GPUTransferBuffer *download;
    SDL_GPUCommandBuffer *cmd;
    SDL_GPUFence *fence;
    uint32_t *pixels = NULL;
    if (texture == NULL) {
        SDL_SetError("nothing drawn yet");
        return NULL;
    }
    SDL_zero(info);
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = bytes;
    download = SDL_CreateGPUTransferBuffer(device, &info);
    cmd = download != NULL ? SDL_AcquireGPUCommandBuffer(device) : NULL;
    if (cmd == NULL) {
        if (download != NULL)
            SDL_ReleaseGPUTransferBuffer(device, download);
        return NULL;
    }
    {
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureRegion region;
        SDL_GPUTextureTransferInfo to;
        SDL_zero(region);
        SDL_zero(to);
        region.texture = texture;
        region.w = (Uint32)w;
        region.h = (Uint32)h;
        region.d = 1;
        to.transfer_buffer = download;
        SDL_DownloadFromGPUTexture(copy, &region, &to);
        SDL_EndGPUCopyPass(copy);
    }
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (fence != NULL && SDL_WaitForGPUFences(device, true, &fence, 1)) {
        const uint8_t *rgba = (const uint8_t *)SDL_MapGPUTransferBuffer(device, download, false);
        pixels = rgba != NULL ? (uint32_t *)SDL_malloc(bytes) : NULL;
        if (pixels != NULL) {
            for (int i = 0; i < w * h; ++i) {
                pixels[i] = (uint32_t)rgba[4 * i] << 16 | (uint32_t)rgba[4 * i + 1] << 8 | rgba[4 * i + 2];
            }
        }
        if (rgba != NULL) {
            SDL_UnmapGPUTransferBuffer(device, download);
        }
    }
    if (fence != NULL) {
        SDL_ReleaseGPUFence(device, fence);
    }
    SDL_ReleaseGPUTransferBuffer(device, download);
    *width = w;
    *height = h;
    return pixels;
}
