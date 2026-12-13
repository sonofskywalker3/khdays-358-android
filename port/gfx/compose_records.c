/* The 2D composed on the CPU for the card to put the 3D in (compose_records.h): compose.h's own functions for the
 * layers, the sprites, the windows and the elements, and records2d.h for what is left to the 3D. */
#if defined(_MSC_VER) && !defined(__clang__)
#pragma runtime_checks("", off)
#pragma optimize("gt", on)
#endif

#include "compose_records.h"

#include <math.h>
#include <string.h>
#if defined(_MSC_VER)
#include <intrin.h> /* _BitScanForward, for compose.h */
#define KR_THREAD __declspec(thread)
#else
#define KR_THREAD _Thread_local
#endif

typedef uint32_t uint;

/* The job's, read by every thread (one job at a time). */
static const uint32_t *kr_desc, *kr_rows;
static const KhdaysGfxMemory *kr_memory;
static uint8_t *const *kr_bg, *const *kr_obj, *const *kr_bgext, *const *kr_objext;
static const uint8_t *kr_palette;
static float kr_pixel;
static const uint32_t *kr_hd_bg, *kr_hd_obj;
static const KhdaysRecordsSheet *kr_sheets;
/* Each thread's: the place in the DS pixel, and the 3D (the reference's only). */
static KR_THREAD float kr_sub_x, kr_sub_y;
static KR_THREAD uint32_t kr_3d;
static KR_THREAD uint32_t kr_hd_seen; /* a mod's tile was looked at: the colour depends on the place */
static KR_THREAD const uint32_t *kr_texels; /* of the sheet read (KD_HD_FIRST names it) */

static inline uint kr_read8(uint8_t *const *page, uint address)
{
    const uint8_t *p = page[address / KHDAYS_VRAM_PAGE];
    return p != NULL ? p[address % KHDAYS_VRAM_PAGE] : 0;
}

static inline uint kr_read16(uint8_t *const *page, uint address)
{
    const uint8_t *p = page[address / KHDAYS_VRAM_PAGE];
    const uint at = address % KHDAYS_VRAM_PAGE & ~1u;
    return p != NULL ? (uint)(p[at] | p[at + 1] << 8) : 0;
}

static inline uint kr_pal16(uint index)
{
    return (uint)(kr_palette[2 * index] | kr_palette[2 * index + 1] << 8);
}

static uint kr_vram16(uint address)
{
    const uint8_t *bank = kr_memory->bank[kr_desc[KD_VRAM] & 3];
    return bank != NULL ? (uint)(bank[address] | bank[address + 1] << 8) : 0;
}

static uint kr_el_texel(uint image, uint i)
{
    const uint32_t *texels = kr_memory->element_texels != NULL ? kr_memory->element_texels(image) : NULL;
    return texels != NULL ? texels[i] : 0;
}

static inline float kr_asfloat(uint u)
{
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static inline uint kr_left_cell(uint cell)
{
    return kr_memory->left_out_cells != NULL ? (kr_memory->left_out_cells[cell >> 3] >> (cell & 7)) & 1u : 0u;
}

static inline uint kr_left_obj(uint i)
{
    return kr_memory->left_out_obj != NULL ? (kr_memory->left_out_obj[i >> 3] >> (i & 7)) & 1u : 0u;
}

static inline uint kr_hd_first(uint id)
{
    kr_texels = kr_sheets[id].texels;
    return 0u;
}

static inline uint kr_hd_texel(uint i)
{
    return kr_texels[i];
}

#define KD_FN static inline
#define KD_VOID void
#define KD_DESC(i) (kr_desc[(i)])
#define KD_BG8(a) kr_read8(kr_bg, (a))
#define KD_BG16(a) kr_read16(kr_bg, (a))
#define KD_OBJ8(a) kr_read8(kr_obj, (a))
#define KD_OBJ16(a) kr_read16(kr_obj, (a))
#define KD_BGEXT16(a) kr_read16(kr_bgext, (a))
#define KD_OBJEXT16(a) kr_read16(kr_objext, (a))
#define KD_PAL16(i) kr_pal16((i))
#define KD_VRAM16(a) kr_vram16((a))
#define KD_3D(x, row) ((void)(x), (void)(row), kr_3d)
#define KD_3D_KNOWN 1
#define KD_HD_SEEN kr_hd_seen
#define KD_HD_BG(u) (kr_hd_bg != NULL ? kr_hd_bg[(u)] : 0u)
#define KD_HD_OBJ(u) (kr_hd_obj != NULL ? kr_hd_obj[(u)] : 0u)
#define KD_HD_FIRST(id) kr_hd_first((id))
#define KD_HD_WIDTH(id) (kr_sheets[(id)].width)
#define KD_HD_HEIGHT(id) (kr_sheets[(id)].height)
#define KD_HD_INFO(id) (kr_sheets[(id)].info)
#define KD_HD_TEXEL(i) kr_hd_texel((i))
#define KD_SUB_X kr_sub_x
#define KD_SUB_Y kr_sub_y
#define KD_PIXEL kr_pixel
#define KD_ELEMENT(i) (kr_memory->elements[(i)])
#define KD_EL_TEXEL(image, i) kr_el_texel((image), (i))
#define KD_ASFLOAT(u) kr_asfloat((u))
#define KD_LEFT_OUT_CELL(c) kr_left_cell((c))
#define KD_LEFT_OUT_OBJ(i) kr_left_obj((i))
#define KD_SPRITE_ROW(row, word) (kr_rows[((uint)(row) & 255u) * 4u + (word)])

#include "compose.h"
#include "records2d.h"
#include "only3d.h"

#define ROW_MOST 1024 /* columns of the widest picture */
#define SCALE_MOST 16

static inline int has3d(const uint32_t *desc)
{
    const uint32_t f = desc[KD_FLAGS];
    return (f & KDF_DISPLAY_MASK) == 1u && !(f & KDF_FORCED_BLANK) && (f & KDF_BG0_IS_3D) && (f & (1u << KDF_BG_ON_SHIFT));
}

int khdays_gfx_records_need_3d(const uint32_t *desc)
{
    return has3d(desc);
}

int khdays_gfx_records_can(const uint32_t *desc, const KhdaysGfxMemory *memory)
{
    if (desc[KD_ELEMENTS] != 0 && memory->elements == NULL) {
        return 0;
    }
    if (!has3d(desc)) {
        return desc[KD_WIDE] == 0;
    }
    if (desc[KD_WIDE] == 0 && (desc[KD_LAYERS + KDL_KIND] & 0xffu) != KDK_3D) {
        return 0;
    }
    for (uint32_t e = 0; e < desc[KD_ELEMENTS]; ++e) {
        /* in the 3D's own slot: mixed with the 3D there, which is not known yet */
        const uint32_t slot = memory->elements[e * KE_WORDS + KE_SLOT];
        if (!(slot & (KES_SPRITES | KES_OVERLAY)) && (slot & KES_NUMBER_MASK) == 0u) {
            return 0;
        }
    }
    return 1;
}

void khdays_gfx_records_begin(const KhdaysRecordsJob *job)
{
    const int b = (job->desc[KD_FLAGS] & KDF_ENGINE_B) != 0;
    uint8_t *const(*page)[KHDAYS_AREA_MAX_PAGES] = (uint8_t *const(*)[KHDAYS_AREA_MAX_PAGES])job->memory->vram->page;
    kr_desc = job->desc;
    kr_rows = job->sprite_rows;
    kr_memory = job->memory;
    kr_hd_bg = job->hd_bg;
    kr_hd_obj = job->hd_obj;
    kr_sheets = job->sheets;
    kr_bg = page[b ? KHDAYS_AREA_BBG : KHDAYS_AREA_ABG];
    kr_obj = page[b ? KHDAYS_AREA_BOBJ : KHDAYS_AREA_AOBJ];
    kr_bgext = page[b ? KHDAYS_AREA_BBGEXT : KHDAYS_AREA_ABGEXT];
    kr_objext = page[b ? KHDAYS_AREA_BOBJEXT : KHDAYS_AREA_AOBJEXT];
    kr_palette = job->memory->palette + (b ? 0x400 : 0);
    kr_pixel = 1.0f / (float)job->scale;
}

/* What lies at a DS pixel but the 3D and the elements: the same at every place in it, but for what `live` says. */
#define LIVE_SPRITES 0x10u
#define LIVE_WINDOW 0x20u
#define LIVE_ALL 0x3fu
typedef struct Dot {
    uint color[4];
    KdSprite spr;
    uint mask_window; /* a sprite's window there, for the mask */
    int mask_at;      /* the DS column the windows are taken at; -1: the picture's margin */
    int x;            /* its DS column (under 0 or past 255 in the margins) */
    int source;       /* the DS column its layers are taken at, or -1 */
    uint live;        /* what a mod's tile was looked at for, different at each place: a bit a layer, LIVE_* */
} Dot;

/* What `of` says of a dot, at this thread's place in it. */
static void dot_fill(Dot *d, int row, uint flags, uint of)
{
    uint live = 0u;
    for (int b = 0; b < 4; ++b) {
        if (of & (1u << (uint)b)) {
            kr_hd_seen = 0u;
            d->color[b] =
                d->source >= 0 && (flags & (1u << (KDF_BG_ON_SHIFT + (uint)b))) && !(b == 0 && (flags & KDF_BG0_IS_3D))
                    ? kd_layer(b, d->source, row)
                    : 0u;
            live |= kr_hd_seen << (uint)b;
        }
    }
    if ((of & LIVE_SPRITES) && d->x >= 0 && d->x < 256 && (flags & KDF_OBJ_ON)) {
        kr_hd_seen = 0u;
        d->spr = kd_sprites(d->x, row);
        live |= kr_hd_seen != 0u ? LIVE_SPRITES : 0u;
    }
    if (d->source >= 0 && d->source != d->x) {
        if (of & LIVE_WINDOW) {
            kr_hd_seen = 0u;
            d->mask_window = (flags & KDF_OBJ_ON) ? kd_sprites(d->source, row).window : 0u;
            live |= kr_hd_seen != 0u ? LIVE_WINDOW : 0u;
        }
    } else {
        d->mask_window = d->spr.window;
    }
    d->live = live;
}

static Dot dot_at(int column, int row, uint flags)
{
    const int margin = (int)KD_DESC(KD_WIDE);
    Dot d;
    int source = -1;
    d.x = column - margin;
    d.spr = kd_no_sprite();
    d.mask_window = 0u;
    if (margin == 0) {
        source = column;
    } else if (column < 256 && kd_side(column, row) < 0) {
        source = column; /* as kd_pixel_wide: a HUD piece moved to a side */
    } else if (d.x - margin >= 0 && kd_side(d.x - margin, row) > 0) {
        source = d.x - margin;
    } else if (d.x >= 0 && d.x < 256 && kd_side(d.x, row) == 0) {
        source = d.x;
    }
    d.source = source;
    d.mask_at = source >= 0 && source != d.x ? source : d.x >= 0 && d.x < 256 ? d.x : -1;
    dot_fill(&d, row, flags, LIVE_ALL);
    return d;
}

/* The record of what lies at a place: kd_pick's order, the 3D's rank in it. */
static KdRecord record_of(const uint color[4], KdSprite spr, uint mask, uint prios, uint flags)
{
    const uint backdrop = KD_DESC(KD_BACKDROP);
    uint layer[3] = {KD_LAYER_BACKDROP, KD_LAYER_BACKDROP, KD_LAYER_BACKDROP}, c[3] = {backdrop, backdrop, backdrop};
    uint found = 0u, rank = 3u, through = 3u, seen = 0u, over = 0u;
    const uint sprite_seen = KD_SEE_THROUGH(spr.color);
    int see = -1;
    KdRecord r;
    for (int b = 0; b < 4 && see < 0; ++b) {
        if (KD_SEE_THROUGH(color[b]) != 0u) {
            see = b; /* kd_through: the first such layer */
            seen = KD_SEE_THROUGH(color[b]);
        }
    }
    for (uint p = 0u; p < 4u && found < 3u; ++p) {
        if (kd_shown(spr.color) != 0u && spr.prio == p && (mask & 0x10u)) {
            if (sprite_seen != 0u && see < 0 && found < 2u) {
                through = found; /* ... or the sprite when no layer is, */
                seen = sprite_seen;
            } else if (sprite_seen != 0u && found == 0u) {
                over = sprite_seen; /* ... or when it lies over them all */
            }
            layer[found] = KD_LAYER_SPRITE;
            c[found++] = kd_keep(spr.color);
        }
        for (int b = 0; b < 4 && found < 3u; ++b) {
            if (((prios >> (2u * (uint)b)) & 3u) != p || !(mask & (1u << (uint)b))) {
                continue;
            }
            if (b == 0 && (flags & KDF_BG0_IS_3D) != 0u) {
                rank = (flags & (1u << KDF_BG_ON_SHIFT)) != 0u ? found : 3u;
            } else if (kd_shown(color[b]) != 0u) {
                if (b == see && found < 2u) {
                    through = found;
                }
                layer[found] = (uint)b;
                c[found++] = kd_keep(color[b]);
            }
        }
    }
    r.word[0] = KR_MIXED << KR_KIND_SHIFT | layer[0] << KR_LAYERS | layer[1] << (KR_LAYERS + 3u) |
                layer[2] << (KR_LAYERS + 6u) | rank << KR_RANK | through << KR_THROUGH |
                (through < 2u ? seen : 0u) << KR_SEEN | ((mask >> 5) & 1u) << KR_EFFECTS |
                (spr.mode & 3u) << KR_SPRITE_MODE | over << KR_OVER;
    r.word[1] = c[0];
    r.word[2] = c[1];
    r.word[3] = c[2];
    return r;
}

static uint colour_of(const uint32_t *d, KdRecord r, uint p3, uint in3d)
{
    return kd_record_colour(d[KD_FLAGS], d[KD_BLEND], d[KD_COEF], d[KD_MASTER], d[KD_BACKDROP], r, p3, in3d);
}

/* A composed colour as the screen's texture holds it (compose2d.hlsl's end), RGBA8. */
static uint32_t stored(uint flags, uint c)
{
    if (flags & KDF_SPLIT) {
        return c;
    }
    if (flags & KDF_FINE) {
        return (c & 0xffffffu) | 0xff000000u;
    }
    return 0xff000000u | ((c & 0x3f3f3fu) << 2) | ((c >> 4) & 0x030303u);
}

/* Whether a blend by the description's own weights leaves the colour as it is: all of it, nothing of what is under it
 * (the field's commands are blended so). */
static int blends_nothing(const uint32_t *desc)
{
    return (desc[KD_COEF] & 31u) == 16u && ((desc[KD_COEF] >> 8) & 31u) == 0u;
}

/* Whether the 3D changes nothing of a KR_MIXED record: it does not show there, or lies under things whose colour
 * takes nothing of it -- no see-through one, and the first not blended with what is under it, were that the 3D. */
static int settled(KdRecord r)
{
    const uint rank = (r.word[0] >> KR_RANK) & 3u, first = (r.word[0] >> KR_LAYERS) & 7u;
    const uint mode = (r.word[0] >> KR_SPRITE_MODE) & 3u, blendw = KD_DESC(KD_BLEND);
    const uint effect = (blendw & (1u << first)) != 0u ? (blendw >> 16) & 3u : 0u;
    if (rank == 3u) {
        return 1;
    }
    if (rank == 0u || ((r.word[0] >> KR_THROUGH) & 3u) != 3u || ((r.word[0] >> KR_OVER) & 0x7fu) != 0u) {
        return 0;
    }
    /* (a semi-transparent sprite is brightened only where it is not blended, which what is under it decides) */
    return rank == 2u || ((r.word[0] >> KR_EFFECTS) & 1u) == 0u || (blends_nothing(kr_desc) && effect < 2u) ||
           (!(first == KD_LAYER_SPRITE && (mode == 1u || mode == 3u)) && effect != 1u);
}

/* The record of one place of a DS pixel: `el_near` the elements that may show there. */
static KdRecord place_record(const Dot *d, int row, uint el_near, int elements, uint prios, uint flags)
{
    uint color[4] = {d->color[0], d->color[1], d->color[2], d->color[3]};
    KdSprite spr = d->spr;
    uint mask;
    KdRecord r;
    if (elements) {
        for (int b = (flags & KDF_BG0_IS_3D) ? 1 : 0; b < 4; ++b) {
            if (flags & (1u << (KDF_BG_ON_SHIFT + (uint)b))) {
                color[b] = kd_element_layer(b, d->x, row, color[b], el_near);
            }
        }
        if (flags & KDF_OBJ_ON) {
            spr = kd_element_sprites(d->x, row, spr, el_near);
        }
    }
    mask = d->mask_at >= 0 ? kd_mask(d->mask_at, row, d->mask_window)
           : ((flags >> KDF_WIN_ON_SHIFT) & 7u) != 0u ? KD_DESC(KD_WINOUT) & 0x3fu
                                                      : 0x3fu;
    r = record_of(color, spr, mask, prios, flags);
    if (settled(r)) {
        r.word[1] = stored(flags, colour_of(kr_desc, r, 0u, 1u));
        r.word[0] = KR_FINAL << KR_KIND_SHIFT;
        r.word[2] = r.word[3] = 0u;
    }
    return r;
}

/* Whether element e shows nothing anywhere in DS pixel (x, row), as compose2d.hlsl element_empty_at finds it: every
 * texel the places in the pixel can fall on is transparent. */
#define ELEMENT_LOOK_MOST 1024
static int element_empty(uint e, int x, int row, uint flags)
{
    const uint32_t *r = kr_memory->elements + e * KE_WORDS;
    const float ex = kr_asfloat(r[KE_X]), ey = kr_asfloat(r[KE_Y]), ew = kr_asfloat(r[KE_W]), eh = kr_asfloat(r[KE_H]);
    const uint iw = r[KE_IW], ih = r[KE_IH], slot = r[KE_SLOT];
    const uint32_t *texels;
    if ((slot & KES_OVERLAY) || ((flags & KDF_SPLIT) && (slot & KES_PICTURE)) || iw == 0u || ih == 0u) {
        return 1; /* never drawn in the composition */
    }
    texels = kr_memory->element_texels != NULL ? kr_memory->element_texels(r[KE_IMAGE]) : NULL;
    if (texels == NULL) {
        return 1;
    }
    const float x0 = (float)x > ex ? (float)x : ex, x1 = (float)x + 1.0f < ex + ew ? (float)x + 1.0f : ex + ew;
    const float y0 = (float)row > ey ? (float)row : ey, y1 = (float)row + 1.0f < ey + eh ? (float)row + 1.0f : ey + eh;
    const int u0 = kd_clampi((int)((x0 - ex) * (float)iw / ew), 0, (int)iw - 1);
    const int u1 = kd_clampi((int)((x1 - ex) * (float)iw / ew), 0, (int)iw - 1);
    const int v0 = kd_clampi((int)((y0 - ey) * (float)ih / eh), 0, (int)ih - 1);
    const int v1 = kd_clampi((int)((y1 - ey) * (float)ih / eh), 0, (int)ih - 1);
    const uint32_t shows = (slot & KES_DIRECT) ? 0xff000000u : KET_OPAQUE;
    if ((u1 - u0 + 1) * (v1 - v0 + 1) > ELEMENT_LOOK_MOST) {
        return 0;
    }
    for (int v = v0; v <= v1; ++v) {
        for (int u = u0; u <= u1; ++u) {
            if (texels[(size_t)v * iw + (size_t)u] & shows) {
                return 0;
            }
        }
    }
    return 1;
}

static int row_parts(const KhdaysRecordsJob *job, int row, int x, int *end)
{
    /* the part of the row that holds column x, or the next one past it; its start, or -1 */
    int start = -1;
    for (int k = 0; k < job->part_count; ++k) {
        const int *r = job->parts[k];
        const int x0 = r[0] > x ? r[0] : x, x1 = r[2] < job->columns ? r[2] : job->columns;
        if (row >= r[1] && row < r[3] && x0 < x1 && (start < 0 || x0 < start)) {
            start = x0;
            *end = x1;
        }
    }
    return start;
}

int khdays_gfx_records_row(const KhdaysRecordsJob *job, int row)
{
    const uint flags = KD_DESC(KD_FLAGS);
    const int n = job->scale, columns = job->columns;
    const int layers = (flags & KDF_DISPLAY_MASK) == 1u && !(flags & KDF_FORCED_BLANK);
    uint32_t *const line = job->picture != NULL ? job->picture + (size_t)row * (size_t)(columns * n) * (size_t)n : NULL;
    uint count = layers ? KD_DESC(KD_ELEMENTS) : 0u, on_row = 0u, far_on_row = 0u, prios = 0u;
    int end = 0;
    if (columns > ROW_MOST || n > SCALE_MOST) {
        return 0;
    }
    for (int b = 0; b < 4; ++b) {
        prios |= ((KD_DESC(KD_LAYERS + (uint)b * KD_LAYER_WORDS + KDL_KIND) >> 8) & 3u) << (2u * (uint)b);
    }
    for (uint e = 0u; e < count; ++e) {
        const uint32_t *r = kr_memory->elements + e * KE_WORDS;
        const float ey = kr_asfloat(r[KE_Y]), eh = kr_asfloat(r[KE_H]);
        if (!((float)row + 1.0f <= ey || (float)row >= ey + eh)) {
            if (e < KD_NEAR_MOST) {
                on_row |= 1u << e;
            } else {
                far_on_row = 1u;
            }
        }
    }
    for (int from = row_parts(job, row, 0, &end); from >= 0; from = row_parts(job, row, end, &end)) {
        for (int column = from; column < end; ++column) {
            uint32_t *const record =
                job->records != NULL ? job->records + ((size_t)row * (size_t)columns + (size_t)column) * 4u : NULL;
            uint el_near = 0u;
            KdRecord first;
            Dot d = {0};
            int each = 0;
            kr_sub_x = kr_sub_y = 0.5f * kr_pixel;
            if (!layers) {
                /* off, a VRAM bank shown, or the main memory: the same at every place */
                first.word[0] = KR_FINAL << KR_KIND_SHIFT;
                first.word[1] = stored(flags, kd_pixel(column, row));
                first.word[2] = first.word[3] = 0u;
            } else {
                d = dot_at(column, row, flags);
                if (on_row != 0u) {
                    uint listed = on_row;
                    while (listed != 0u) {
                        const uint e = kd_low_bit(listed);
                        const uint32_t *r = kr_memory->elements + e * KE_WORDS;
                        const float ex = kr_asfloat(r[KE_X]), ew = kr_asfloat(r[KE_W]);
                        listed &= listed - 1u;
                        if (!((float)d.x + 1.0f <= ex || (float)d.x >= ex + ew) && !element_empty(e, d.x, row, flags)) {
                            el_near |= 1u << e;
                        }
                    }
                }
                each = n > 1 && (el_near != 0u || far_on_row != 0u || d.live != 0u);
                first = place_record(&d, row, el_near, el_near != 0u || far_on_row != 0u, prios, flags);
            }
            if (each) {
                KdRecord all[SCALE_MOST * SCALE_MOST];
                const uint live = d.live;
                int same = 1;
                all[0] = first;
                for (int fy = 0; fy < n; ++fy) {
                    kr_sub_y = ((float)fy + 0.5f) / (float)n;
                    for (int fx = fy == 0 ? 1 : 0; fx < n; ++fx) {
                        kr_sub_x = ((float)fx + 0.5f) / (float)n;
                        if (live != 0u) {
                            dot_fill(&d, row, flags, live);
                        }
                        all[fy * n + fx] =
                            place_record(&d, row, el_near, el_near != 0u || far_on_row != 0u, prios, flags);
                        same = same && memcmp(&all[fy * n + fx], &first, sizeof(first)) == 0;
                    }
                }
                if (!same) {
                    if (line != NULL) {
                        for (int fy = 0; fy < n; ++fy) {
                            for (int fx = 0; fx < n; ++fx) {
                                line[(size_t)fy * (size_t)(columns * n) + (size_t)(column * n + fx)] =
                                    all[fy * n + fx].word[1];
                            }
                        }
                    } else if (record != NULL) {
                        const int at = job->take(job->user, n * n);
                        if (at < 0) {
                            return 0;
                        }
                        memcpy(job->records + (size_t)at * 4u, all, sizeof(KdRecord) * (size_t)(n * n));
                        record[0] = KR_PLACES << KR_KIND_SHIFT;
                        record[1] = (uint32_t)at;
                        record[2] = record[3] = 0u;
                    }
                    continue;
                }
            }
            if (line != NULL) {
                for (int fy = 0; fy < n; ++fy) {
                    for (int fx = 0; fx < n; ++fx) {
                        line[(size_t)fy * (size_t)(columns * n) + (size_t)(column * n + fx)] = first.word[1];
                    }
                }
            } else if (record != NULL) {
                memcpy(record, first.word, sizeof(first.word));
            }
        }
    }
    return 1;
}

int khdays_gfx_only3d_can(const uint32_t *desc)
{
    const uint flags = desc[KD_FLAGS], effect = (desc[KD_BLEND] >> 16) & 3u;
    /* no colour effect on the 3D or the backdrop, but the 3D's own translucency */
    const int plain = effect == 0u || (desc[KD_BLEND] & (1u << KD_LAYER_BACKDROP | (effect == 1u ? 0u : 1u))) == 0u;
    return plain && desc[KD_HOFS3D] == 0u && (flags & KDF_BG0_IS_3D) != 0u && (flags & (1u << KDF_BG_ON_SHIFT)) != 0u;
}

int khdays_gfx_record_only3d(const uint32_t *record)
{
    /* (with no effect, whether the window lets them apply or how a sprite that is not there blends says nothing) */
    const uint kept = ~(1u << KR_EFFECTS | 3u << KR_SPRITE_MODE);
    return (record[0] & kept) == (KR_MIXED << KR_KIND_SHIFT | KD_LAYER_BACKDROP << KR_LAYERS |
                                  KD_LAYER_BACKDROP << (KR_LAYERS + 3u) | KD_LAYER_BACKDROP << (KR_LAYERS + 6u) |
                                  3u << KR_THROUGH);
}

int khdays_gfx_record_final(const uint32_t *records, const uint32_t *record, int scale)
{
    if (record[0] >> KR_KIND_SHIFT == KR_PLACES) {
        for (int i = 0; i < scale * scale; ++i) {
            if (records[((size_t)record[1] + (size_t)i) * KHDAYS_RECORD_WORDS] >> KR_KIND_SHIFT != KR_FINAL) {
                return 0;
            }
        }
        return 1;
    }
    return record[0] >> KR_KIND_SHIFT == KR_FINAL;
}

int khdays_gfx_over_can(const uint32_t *desc)
{
    const uint flags = desc[KD_FLAGS], blendw = desc[KD_BLEND];
    /* the 3D moved sideways (the pause menu's model): its columns wrap, and beside them kd_split has it as drawn */
    const int placed = desc[KD_HOFS3D] == 0u || ((flags & KDF_SPLIT) == 0u && desc[KD_WIDE] == 0u);
    return placed && (flags & KDF_BG0_IS_3D) != 0u && (flags & (1u << KDF_BG_ON_SHIFT)) != 0u &&
           (((blendw >> 16) & 3u) < 2u || (blendw & 1u) == 0u); /* (the 3D not brightened) */
}

/* Whether the 3D lies over everything there, and what it lies over has no effect of its own. */
static int plainly_under(const uint32_t *desc, const uint32_t *record)
{
    const uint w = record[0], first = (w >> KR_LAYERS) & 7u, mode = (w >> KR_SPRITE_MODE) & 3u;
    if (w >> KR_KIND_SHIFT == KR_FINAL) {
        return 1;
    }
    return w >> KR_KIND_SHIFT == KR_MIXED && ((w >> KR_RANK) & 3u) == 0u && ((w >> KR_THROUGH) & 3u) == 3u &&
           ((w >> KR_OVER) & 0x7fu) == 0u &&
           (((w >> KR_EFFECTS) & 1u) == 0u ||
            ((blends_nothing(desc) || !(first == KD_LAYER_SPRITE && (mode == 1u || mode == 3u))) &&
             (((desc[KD_BLEND] >> 16) & 3u) == 0u || (desc[KD_BLEND] & (1u << first)) == 0u ||
              (((desc[KD_BLEND] >> 16) & 3u) == 1u && blends_nothing(desc)))));
}

int khdays_gfx_record_over(const uint32_t *desc, const uint32_t *records, const uint32_t *record, int scale)
{
    if (record[0] >> KR_KIND_SHIFT == KR_PLACES) {
        for (int i = 0; i < scale * scale; ++i) {
            if (!plainly_under(desc, records + ((size_t)record[1] + (size_t)i) * KHDAYS_RECORD_WORDS)) {
                return 0;
            }
        }
        return 1;
    }
    return plainly_under(desc, record);
}

uint32_t khdays_gfx_over_colour(const uint32_t *desc, const uint32_t *record, uint32_t p3)
{
    return record[0] >> KR_KIND_SHIFT == KR_FINAL
               ? record[1]
               : kt_over(khdays_gfx_only3d_form(desc), (desc[KD_FLAGS] & KDF_FINE) != 0u ? 1u : 0u, desc[KD_BLEND],
                         (record[0] >> KR_LAYERS) & 7u, record[1], desc[KD_MASTER], p3);
}

uint32_t khdays_gfx_only3d_form(const uint32_t *desc)
{
    return (desc[KD_FLAGS] & KDF_SPLIT) != 0u ? KT_SPLIT : KT_SCREEN;
}

uint32_t khdays_gfx_only3d_blends(const uint32_t *desc)
{
    return (desc[KD_BLEND] >> (8u + KD_LAYER_BACKDROP)) & 1u;
}

uint32_t khdays_gfx_only3d_colour(const uint32_t *desc, uint32_t p3)
{
    return kt_colour(khdays_gfx_only3d_form(desc), (desc[KD_FLAGS] & KDF_FINE) != 0u ? 1u : 0u,
                     khdays_gfx_only3d_blends(desc), desc[KD_BACKDROP], desc[KD_MASTER], p3);
}

uint32_t khdays_gfx_record_colour(const uint32_t *desc, const uint32_t *record, uint32_t p3, int in3d)
{
    KdRecord r;
    memcpy(r.word, record, sizeof(r.word));
    return (r.word[0] >> KR_KIND_SHIFT) == KR_FINAL ? r.word[1]
                                                    : stored(desc[KD_FLAGS], colour_of(desc, r, p3, (uint)in3d));
}

uint32_t khdays_gfx_records_reference(const KhdaysRecordsJob *job, int x, int row, int fx, int fy, uint32_t p3)
{
    uint32_t c;
    kr_sub_x = ((float)fx + 0.5f) / (float)job->scale;
    kr_sub_y = ((float)fy + 0.5f) / (float)job->scale;
    kr_3d = p3;
    c = KD_DESC(KD_WIDE) != 0u ? kd_pixel_wide(x, row) : kd_pixel(x, row);
    kr_3d = 0u;
    return stored(KD_DESC(KD_FLAGS), c);
}
