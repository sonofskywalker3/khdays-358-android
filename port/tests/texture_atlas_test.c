/* The 3D's decoded textures (gpu/texture_atlas.c): every format's texels against the DS's own rules
 * (gpu/texdecode.h), decoded again only when their memory changed, and a full picture emptied later. */
#include "../gpu/texdecode.h"
#include "../gpu/texture_atlas.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

static uint8_t tex[0x80000], palette[0x18000];
static uint32_t tex_version[32], palette_version[6];
static const KhdaysAtlasSource source = {tex, palette, tex_version, palette_version};
static KhdaysVramPages pages;
static uint32_t seed = 1;

static uint32_t rnd(uint32_t n)
{
    seed = seed * 1103515245u + 12345u;
    return (seed >> 8) % n;
}

static uint32_t param_of(uint32_t format, uint32_t wide, uint32_t high, uint32_t address, uint32_t clear)
{
    return address / 8u | wide << 20 | high << 23 | format << 26 | clear << 29;
}

/* The texels at `place` that are not the DS's. */
static int wrong(uint32_t param, uint32_t pltt, uint32_t place, int alpha)
{
    const uint32_t *at = khdays_atlas_texels() + (place >> 8 & 255u) * 8u * KHDAYS_ATLAS_W + (place & 255u) * 8u;
    int w, h, bad = 0, clear = 0, between = 0;
    khdays_tex_size(param, &w, &h);
    for (int t = 0; t < h; ++t) {
        for (int s = 0; s < w; ++s) {
            const uint32_t want = khdays_tex_texel(&pages, param, pltt, s, t), got = at[t * KHDAYS_ATLAS_W + s];
            const uint32_t a = want >> 16;
            bad += a != got >> 27 || (a != 0u && ((want & 31u) != (got >> 3 & 31u) || (want >> 5 & 31u) != (got >> 11 & 31u) ||
                                                 (want >> 10 & 31u) != (got >> 19 & 31u)));
            clear |= a == 0u;
            between |= a != 0u && a != 31u;
        }
    }
    return bad + (alpha != (between ? KHDAYS_ATLAS_BLENDED : clear ? KHDAYS_ATLAS_CUT : KHDAYS_ATLAS_WHOLE));
}

static int changes(void)
{
    int n;
    khdays_atlas_changed(&n);
    khdays_atlas_taken();
    return n;
}

int main(void)
{
    int alpha = -1;
    uint32_t place;
    for (uint32_t i = 0; i < sizeof(tex); ++i) {
        tex[i] = (uint8_t)rnd(256);
    }
    for (uint32_t i = 0; i < sizeof(palette); ++i) {
        palette[i] = (uint8_t)rnd(256);
    }
    for (uint32_t i = 0; i < 32; ++i) {
        pages.page[KHDAYS_AREA_TEX][i] = tex + i * KHDAYS_VRAM_PAGE;
    }
    for (uint32_t i = 0; i < 6; ++i) {
        pages.page[KHDAYS_AREA_TEXPAL][i] = palette + i * KHDAYS_VRAM_PAGE;
    }
    CHECK(khdays_atlas_begin(&source));
    for (uint32_t format = 1; format < 8; ++format) {
        for (int k = 0; k < 12; ++k) {
            const uint32_t param = param_of(format, rnd(5), rnd(5), rnd(0x10000) * 8u, rnd(2)), pltt = rnd(0x1800);
            place = khdays_atlas_place(param | rnd(16) << 16, pltt, &alpha); /* (repeated or flipped: the same) */
            CHECK(place != 0u && wrong(param, pltt, place, alpha) == 0);
        }
    }
    CHECK(khdays_atlas_place(0, 0, &alpha) == 0u);                                  /* no texture */
    CHECK(khdays_atlas_place(param_of(4, 7, 7, 0, 0), 0, &alpha) == 0u);            /* 1024 x 1024 */
    changes();
    khdays_atlas_forget();

    /* the same texture again: nothing to copy until what it reads changes */
    {
        const uint32_t param = param_of(4, 2, 2, 0x4000, 0), pltt = 0x10;
        memset(tex + 0x4000, 1, 32 * 32);
        place = khdays_atlas_place(param, pltt, &alpha);
        CHECK(alpha == KHDAYS_ATLAS_WHOLE && changes() == 1);
        khdays_atlas_begin(&source);
        CHECK(khdays_atlas_place(param, pltt, &alpha) == place && changes() == 0);
        tex[0x9000] ^= 1; /* a page it does not read */
        ++tex_version[2];
        palette[0x1800] ^= 1; /* its palette's page, not its colours */
        ++palette_version[0];
        khdays_atlas_begin(&source);
        CHECK(khdays_atlas_place(param, pltt, &alpha) == place && changes() == 0);
        palette[0x102] ^= 1;
        ++palette_version[0];
        khdays_atlas_begin(&source);
        CHECK(khdays_atlas_place(param, pltt, &alpha) == place && changes() == 1 && wrong(param, pltt, place, alpha) == 0);
        tex[0x4000] = 2;
        ++tex_version[1];
        khdays_atlas_begin(&source);
        CHECK(khdays_atlas_place(param, pltt, &alpha) == place && changes() == 1 && wrong(param, pltt, place, alpha) == 0);
    }

    /* a full picture: the rest have no place, until it is emptied for a later list */
    {
        int placed = 0, lists = 0;
        khdays_atlas_forget();
        for (uint32_t i = 0; i < 64; ++i) {
            placed += khdays_atlas_place(param_of(4, 5, 5, i * 8u, 0), 0, &alpha) != 0u;
        }
        CHECK(placed == KHDAYS_ATLAS_W / 256 * (KHDAYS_ATLAS_H / 256));
        for (place = 0; place == 0u && lists < 1000; ++lists) {
            khdays_atlas_begin(&source);
            place = khdays_atlas_place(param_of(4, 5, 5, 63 * 8u, 0), 0, &alpha);
        }
        CHECK(place != 0u && lists > 1 && wrong(param_of(4, 5, 5, 63 * 8u, 0), 0, place, alpha) == 0);
    }
    khdays_atlas_close();
    if (failures == 0) {
        fprintf(stderr, "texture atlas: ok\n");
    }
    return failures != 0;
}
