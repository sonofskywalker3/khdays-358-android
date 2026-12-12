/* The 3D's textures decoded into one picture (texture_atlas.h). */
#if defined(_MSC_VER) && !defined(__clang__)
#pragma runtime_checks("", off)
#pragma optimize("gt", on)
#endif

#include "texture_atlas.h"
#include "texdecode.h"

#include <stdlib.h>
#include <string.h>

#define TEX_BYTES 0x80000u
#define PALETTE_BYTES 0x18000u
#define TEX_PAGES (TEX_BYTES / KHDAYS_VRAM_PAGE)
#define PALETTE_PAGES (PALETTE_BYTES / KHDAYS_VRAM_PAGE)
#define PARAM_BITS 0x3ff0ffffu       /* the address, the size, the format and the colour-0 bit */
#define TEXELS_MOST (512 * 512)      /* a larger one is a wrong size: no texture of the DS's memory needs it */
#define ENTRIES 2048
#define SLOTS (ENTRIES * 2)
#define SIZES 8                      /* 8 to 1024 texels */
#define LISTS_BEFORE_EMPTIED 300u    /* a full picture is emptied no oftener than this */

typedef struct Entry {
    uint32_t param, pltt, place;
    int x, y, w, h, alpha;
    uint32_t checked;                /* the list it was last known good at */
    uint32_t tex_pages;              /* the pages it reads, a bit each */
    uint32_t palette_pages;
    uint32_t palette_from, palette_to; /* the palette bytes it reads (none: from > to), and their hash */
    uint64_t palette_hash;
} Entry;

static Entry entries[ENTRIES];
static int entry_count;
static uint16_t slots[SLOTS]; /* an entry's index plus one */
static uint32_t *texels;
static KhdaysAtlasRect changed[ENTRIES];
static int changed_count;
/* each height's shelf being filled, and the first free row */
static int shelf_y[SIZES], shelf_x[SIZES], next_row;
static int full;
static uint32_t lists = 1u, emptied;
static KhdaysAtlasSource from;
static uint32_t tex_seen[TEX_PAGES], palette_seen[PALETTE_PAGES];
static uint32_t tex_changed[TEX_PAGES], palette_changed[PALETTE_PAGES]; /* the list each page's count moved at */

static uint32_t wide5(uint32_t c)
{
    return c << 3 | c >> 2;
}

/* A BGR555 colour with alpha 0-31 as the picture holds it. */
static uint32_t stored(uint32_t bgr, uint32_t alpha)
{
    return wide5(bgr & 31u) | wide5((bgr >> 5) & 31u) << 8 | wide5((bgr >> 10) & 31u) << 16 | wide5(alpha) << 24;
}

static uint32_t tex8(uint32_t address)
{
    return from.tex[address & (TEX_BYTES - 1u)];
}

/* The colour at a palette address, which the entry is noted to read. */
static uint32_t palette16(Entry *e, uint32_t address)
{
    address %= PALETTE_BYTES;
    e->palette_from = address < e->palette_from ? address : e->palette_from;
    e->palette_to = address + 1u > e->palette_to ? address + 1u : e->palette_to;
    return from.palette[address] | (uint32_t)from.palette[address + 1u] << 8;
}

static uint64_t palette_hash(const Entry *e)
{
    uint64_t h = 0xcbf29ce484222325u;
    for (uint32_t i = e->palette_from; i < e->palette_to; i += 2u) {
        h = (h ^ (uint64_t)(from.palette[i] | (uint32_t)from.palette[i + 1u] << 8)) * 0x100000001b3u;
    }
    return h;
}

static void note_tex(Entry *e, uint32_t address, uint32_t bytes)
{
    if (bytes >= TEX_BYTES) {
        e->tex_pages = 0xffffffffu;
        return;
    }
    for (uint32_t at = address & ~(KHDAYS_VRAM_PAGE - 1u); at < address + bytes; at += KHDAYS_VRAM_PAGE) {
        e->tex_pages |= 1u << ((at & (TEX_BYTES - 1u)) / KHDAYS_VRAM_PAGE);
    }
}

/* The compressed format (5), a block of 4 x 4 texels at a time: its four colours once (khdays_tex_texel's rules). */
static void decode_blocks(Entry *e, uint32_t base, uint32_t *out)
{
    const int across = e->w / 4;
    for (int b = 0; b < across * (e->h / 4); ++b) {
        const uint32_t block = base + (uint32_t)b * 4u;
        const uint32_t second = 0x20000u + (block & 0x1ffffu) / 2u + (block >= 0x40000u ? 0x10000u : 0u);
        const uint32_t info = tex8(second) | tex8(second + 1u) << 8;
        const uint32_t at = e->pltt * 16u + (info & 0x3fffu) * 4u, mode = info >> 14;
        const uint32_t c0 = palette16(e, at) & 0x7fffu, c1 = palette16(e, at + 2u) & 0x7fffu;
        uint32_t colour[4];
        uint32_t *to = out + (size_t)(b / across * 4) * KHDAYS_ATLAS_W + (size_t)(b % across) * 4u;
        note_tex(e, second, 2u);
        colour[0] = stored(c0, 31u);
        colour[1] = stored(c1, 31u);
        colour[2] = colour[3] = 0u;
        if (mode == 0u || mode == 2u) {
            colour[2] = stored(palette16(e, at + 4u) & 0x7fffu, 31u);
            if (mode == 2u) {
                colour[3] = stored(palette16(e, at + 6u) & 0x7fffu, 31u);
            }
        } else {
            uint32_t two = 0u, three = 0u;
            for (uint32_t sh = 0u; sh < 15u; sh += 5u) {
                const uint32_t p = (c0 >> sh) & 31u, q = (c1 >> sh) & 31u;
                two |= (mode == 1u ? (p + q) / 2u : (p * 5u + q * 3u) / 8u) << sh;
                three |= ((p * 3u + q * 5u) / 8u) << sh;
            }
            colour[2] = stored(two, 31u);
            if (mode == 3u) {
                colour[3] = stored(three, 31u);
            }
        }
        for (int t = 0; t < 4; ++t) {
            const uint32_t bits = tex8(block + (uint32_t)t);
            for (int s = 0; s < 4; ++s) {
                to[t * KHDAYS_ATLAS_W + s] = colour[(bits >> (2 * s)) & 3u];
            }
        }
    }
}

/* Decodes the entry's texture into its place, and notes what it read and what it lets through. */
static void decode(Entry *e)
{
    const uint32_t base = (e->param & 0xffffu) * 8u, format = (e->param >> 26) & 7u;
    const uint32_t first = e->pltt * (format == 2u ? 8u : 16u), count = (uint32_t)(e->w * e->h);
    uint32_t *const out = texels + (size_t)e->y * KHDAYS_ATLAS_W + (size_t)e->x;
    int clear = 0, between = 0;
    e->tex_pages = e->palette_pages = 0u;
    e->palette_from = PALETTE_BYTES;
    e->palette_to = 0u;
    if (format == 5u) {
        note_tex(e, base, count / 4u);
        decode_blocks(e, base, out);
    } else if (format == 7u) {
        note_tex(e, base, count * 2u);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t v = tex8(base + i * 2u) | tex8(base + i * 2u + 1u) << 8;
            out[(i / (uint32_t)e->w) * KHDAYS_ATLAS_W + i % (uint32_t)e->w] = stored(v & 0x7fffu, v & 0x8000u ? 31u : 0u);
        }
    } else {
        /* a palette: each value a texel can have, then the texels (`bits` each) */
        const uint32_t bits = format == 2u ? 2u : format == 3u ? 4u : 8u, values = 1u << bits;
        uint32_t colour[256];
        for (uint32_t v = 0; v < values; ++v) {
            if (format == 1u) {
                colour[v] = stored(palette16(e, first + (v & 31u) * 2u) & 0x7fffu, (v >> 5) * 4u + (v >> 5) / 2u);
            } else if (format == 6u) {
                colour[v] = stored(palette16(e, first + (v & 7u) * 2u) & 0x7fffu, v >> 3);
            } else {
                colour[v] = v == 0u && ((e->param >> 29) & 1u) != 0u
                                ? 0u
                                : stored(palette16(e, first + v * 2u) & 0x7fffu, 31u);
            }
        }
        note_tex(e, base, count * bits / 8u);
        for (int t = 0; t < e->h; ++t) {
            uint32_t *const row = out + (size_t)t * KHDAYS_ATLAS_W;
            const uint32_t at = base + (uint32_t)(t * e->w) * bits / 8u;
            for (uint32_t s = 0; s < (uint32_t)e->w; ++s) {
                row[s] = colour[(tex8(at + s * bits / 8u) >> (s * bits & 7u)) & (values - 1u)];
            }
        }
    }
    for (int t = 0; t < e->h && !between; ++t) {
        const uint32_t *const row = out + (size_t)t * KHDAYS_ATLAS_W;
        for (int s = 0; s < e->w; ++s) {
            const uint32_t a = row[s] >> 24;
            clear |= a == 0u;
            between |= a != 0u && a != 255u;
        }
    }
    e->alpha = between ? KHDAYS_ATLAS_BLENDED : clear ? KHDAYS_ATLAS_CUT : KHDAYS_ATLAS_WHOLE;
    for (uint32_t at = e->palette_from & ~(KHDAYS_VRAM_PAGE - 1u); at < e->palette_to; at += KHDAYS_VRAM_PAGE) {
        e->palette_pages |= 1u << (at / KHDAYS_VRAM_PAGE);
    }
    e->palette_hash = palette_hash(e);
}

static void note_changed(const Entry *e)
{
    for (int i = 0; i < changed_count; ++i) {
        if (changed[i].x == e->x && changed[i].y == e->y) {
            return;
        }
    }
    changed[changed_count].x = e->x;
    changed[changed_count].y = e->y;
    changed[changed_count].w = e->w;
    changed[changed_count++].h = e->h;
}

/* A place w x h (powers of two from 8) on its height's shelf, or a new shelf. */
static int make_room(Entry *e)
{
    int size = 0;
    while (8 << size < e->h) {
        ++size;
    }
    if (shelf_y[size] < 0 || shelf_x[size] + e->w > KHDAYS_ATLAS_W) {
        if (next_row + e->h > KHDAYS_ATLAS_H) {
            return 0;
        }
        shelf_y[size] = next_row;
        shelf_x[size] = 0;
        next_row += e->h;
    }
    e->x = shelf_x[size];
    e->y = shelf_y[size];
    shelf_x[size] += e->w;
    return 1;
}

void khdays_atlas_forget(void)
{
    entry_count = changed_count = next_row = full = 0;
    memset(slots, 0, sizeof(slots));
    for (int i = 0; i < SIZES; ++i) {
        shelf_y[i] = -1;
    }
    emptied = lists;
}

int khdays_atlas_begin(const KhdaysAtlasSource *source)
{
    if (texels == NULL) {
        texels = (uint32_t *)calloc((size_t)KHDAYS_ATLAS_W * KHDAYS_ATLAS_H, sizeof(uint32_t));
        if (texels == NULL) {
            return 0;
        }
        khdays_atlas_forget();
    }
    from = *source;
    ++lists;
    for (uint32_t n = 0; n < TEX_PAGES; ++n) {
        if (tex_seen[n] != from.tex_version[n]) {
            tex_seen[n] = from.tex_version[n];
            tex_changed[n] = lists;
        }
    }
    for (uint32_t n = 0; n < PALETTE_PAGES; ++n) {
        if (palette_seen[n] != from.palette_version[n]) {
            palette_seen[n] = from.palette_version[n];
            palette_changed[n] = lists;
        }
    }
    if (full && lists - emptied >= LISTS_BEFORE_EMPTIED) {
        khdays_atlas_forget();
    }
    return 1;
}

static int moved(uint32_t pages, const uint32_t *at, uint32_t count, uint32_t since)
{
    for (uint32_t n = 0; n < count; ++n) {
        if ((pages >> n & 1u) != 0u && at[n] > since) {
            return 1;
        }
    }
    return 0;
}

uint32_t khdays_atlas_place(uint32_t tex, uint32_t pltt, int *alpha)
{
    const uint32_t param = tex & PARAM_BITS, format = (tex >> 26) & 7u;
    uint32_t slot;
    Entry *e;
    if (texels == NULL || format == 0u) {
        return 0u;
    }
    pltt = format == 7u ? 0u : pltt;
    slot = (param * 2654435761u ^ pltt * 2246822519u) >> 8;
    for (slot %= SLOTS; slots[slot] != 0; slot = (slot + 1u) % SLOTS) {
        e = &entries[slots[slot] - 1];
        if (e->param != param || e->pltt != pltt) {
            continue;
        }
        if (e->checked != lists) {
            if (moved(e->tex_pages, tex_changed, TEX_PAGES, e->checked) ||
                (moved(e->palette_pages, palette_changed, PALETTE_PAGES, e->checked) &&
                 palette_hash(e) != e->palette_hash)) {
                decode(e);
                note_changed(e);
            }
            e->checked = lists;
        }
        *alpha = e->alpha;
        return e->place;
    }
    e = &entries[entry_count];
    if (full || entry_count == ENTRIES) {
        full = 1;
        return 0u;
    }
    khdays_tex_size(param, &e->w, &e->h);
    if (e->w * e->h > TEXELS_MOST) {
        return 0u;
    }
    if (!make_room(e)) {
        full = 1;
        return 0u;
    }
    e->param = param;
    e->pltt = pltt;
    e->place = KHDAYS_ATLAS_PLACED | (uint32_t)(e->x / 8) | (uint32_t)(e->y / 8) << 8;
    e->checked = lists;
    slots[slot] = (uint16_t)++entry_count;
    decode(e);
    note_changed(e);
    *alpha = e->alpha;
    return e->place;
}

const uint32_t *khdays_atlas_texels(void)
{
    return texels;
}

const KhdaysAtlasRect *khdays_atlas_changed(int *count)
{
    *count = changed_count;
    return changed;
}

void khdays_atlas_taken(void)
{
    changed_count = 0;
}

void khdays_atlas_close(void)
{
    free(texels);
    texels = NULL;
    entry_count = changed_count = 0;
}
