/* The title on a taller second display (lower_screens.h, docs/LOWER_DISPLAY.md): its artwork enlarged until
 * it is as tall as the display, the white of its left side left out so that nobody on it is, and the menu's
 * bars at the left edge at their own size.
 *
 * The bars are sprites with the artwork painted into them (136 x 24 each: a bar is see-through, and fades out
 * to the right over what lies behind it), so a bar cannot be moved as it is: past its words it would show the
 * artwork of where it was. The renderer composes the rows again without the sprites (the artwork alone:
 * gfx_render.h khdays_gfx_render_set_lower_rows), and each pixel of a bar past its words is drawn as it would
 * be over the artwork of its new place: its own colour, with the artwork's change behind it by as much as the
 * bar lets through there (khdays_lower_title_blend). */
#include "lower_pixels.h"

#include <math.h>
#include <string.h>

#define TITLE_FOOT 180  /* the copyright line's grey band from here to the bottom */
#define TITLE_TEXT 186  /* a row of the band beside its text */
#define TITLE_PLAIN_X 2 /* a column of the band plain in every row */
#define TITLE_RIGHT 251 /* the artwork's column after the last anyone is drawn in (Mickey's ear) */

#define ROWS_FROM 64   /* the rows asked again without the sprites: all a bar can be in */
#define ROWS_COUNT 116 /* ... to the band */
#define ROWS_SHORT 2   /* the last of them a picture scaled between whole sizes may lack: no bar is there */
#define ROWS_USED_TO 172 /* ... so the artwork from this row on is the picture's own (no sprite reaches it) */
#define LAYER_OBJ 0x10u /* compose.h KDF_OBJ_ON */

#define BAR_W KHDAYS_LOWER_BAR_W
#define BAR_PROBE_A 2      /* a bar's rows: the frame differs from the artwork at these columns ... */
#define BAR_PROBE_B 12
#define BAR_DIFFERS 24     /* ... by this much (the channels' sum), the picture not faded */
#define BAR_ROWS_MIN 6     /* fewer rows than this are not a bar */
#define BAR_SOLID 80       /* a bar is copied as it is up to this column at least: nearly solid there */
#define BAR_WORDS_FROM 16  /* its words begin after its mark */
#define BAR_WORDS_GAP 9    /* ... and run on to the first gap wider than this */
#define BAR_WORDS_AFTER 3  /* the columns kept after their last */
#define STANDS_OUT 150     /* a letter's pixel: this much darker than the artwork under it, or lighter and ... */
#define LETTER_WHITE 55    /* ... within this of the artwork's white, a channel */
#define LETTER_FILL 31     /* a letter's white beside such a pixel: within this of it */
#define FROM_BAR 90        /* ... and this far from what the bar alone would be there (its body is no letter) */
#define FADE_WHITE_Y 178   /* the artwork's white over the band, at its left end */
#define FADE_FULL 363      /* how far that white is from the band's grey (the channels' sum), the picture not faded */
#define FADE_LEAST 32      /* fainter than this of FADE_FULL in 256ths, no bar is looked for */

/* How much of a bar shows over what is behind it past BAR_SOLID, measured on the game's frames (the same in
 * every language and menu): its body 0.8 at column 80 and none from 126, its bottom line 1 at 84 and none
 * from 136; in 256ths. */
#define BODY_FULL 205
#define BODY_FROM 80
#define BODY_TO 126
#define LINE_FULL 256
#define LINE_FROM 84
#define LINE_TO 136

enum { KIND_BAR, KIND_WORD, KIND_ARTWORK };

int khdays_lower_title_tell(const uint32_t *ds)
{
    const uint32_t band = at(ds, 0, TITLE_FOOT);
    return grey(band) && sum(band) > 0 && at(ds, 0, H - 1) == band && at(ds, W / 2, TITLE_FOOT) == band &&
           at(ds, W / 2, TITLE_FOOT + 1) == band && at(ds, 2, TITLE_TEXT) == band &&
           sum(at(ds, 0, TITLE_FOOT - 2)) > sum(band); /* the picture's white above it */
}

/* The artwork alone at DS pixel (x, y) of the rows asked again (ds: the screen's rows, then those). */
static uint32_t artwork(const uint32_t *ds, int x, int y)
{
    return ds[(H + y - ROWS_FROM) * W + x];
}

/* How far the picture is faded (to black as it comes, to white as a game starts): the contrast left between
 * the artwork's white and the band's grey, in 256ths of the whole, and that white. Every difference the bars
 * are measured by is that much smaller. */
typedef struct Fade {
    int left;
    uint32_t white;
} Fade;

static Fade fade_of(const uint32_t *ds)
{
    Fade f;
    int d;
    f.white = at(ds, 0, FADE_WHITE_Y);
    d = sum(f.white) - sum(at(ds, 0, TITLE_FOOT));
    d = d < 0 ? -d : d;
    f.left = d >= FADE_FULL ? 256 : d * 256 / FADE_FULL;
    return f;
}

static int differs(const uint32_t *ds, const Fade *f, int x, int y)
{
    const int d = sum(at(ds, x, y)) - sum(artwork(ds, x, y)), least = BAR_DIFFERS * f->left / 256;
    return d > least || d < -least;
}

/* As white as the artwork's white, within `within` a channel (faded as the picture is). */
static int white(const Fade *f, uint32_t c, int within)
{
    const int w = within * f->left / 256;
    return red(c) >= red(f->white) - w && green(c) >= green(f->white) - w && blue(c) >= blue(f->white) - w;
}

static int shows_through(int full, int from, int to, int x)
{
    return x <= from ? 256 - full : x >= to ? 256 : 256 - full * (to - x) / (to - from);
}

/* A pixel of bar `b` that stands out as a letter does: its dark edge on the lighter picture, or its white on a
 * darker one -- and not what the bar alone would be there (its colour at its left end, let through by its
 * body's curve from there on): the body stands out from the picture too. */
static int stands_out(const uint32_t *ds, const Fade *f, const KhdaysLowerBar *b, int x, int y)
{
    uint32_t c, a;
    int d, through, alone;
    if (y < b->r0 || y >= b->r1 - 1 || x < 0 || x >= BAR_W) {
        return 0;
    }
    c = at(ds, x, y);
    a = artwork(ds, x, y);
    d = sum(a) - sum(c);
    if (!(d > STANDS_OUT * f->left / 256 || (d < -STANDS_OUT * f->left / 256 && white(f, c, LETTER_WHITE)))) {
        return 0;
    }
    /* the bar alone: from its left end's colour to the artwork's, by what its body lets through past BODY_FROM */
    through = (shows_through(BODY_FULL, BODY_FROM, BODY_TO, x) - (256 - BODY_FULL)) * 256 / BODY_FULL;
    alone = sum(at(ds, 1, y)) + through * (sum(a) - sum(at(ds, 1, y))) / 256;
    d = sum(c) - alone;
    return d > FROM_BAR * f->left / 256 || d < -FROM_BAR * f->left / 256;
}

/* The bars of this frame: their rows (before `last_row`, as far as the artwork's rows are there), where their
 * words end, and what each pixel is. */
static void measure(const uint32_t *ds, int last_row, float zoom, KhdaysLowerBars *bars)
{
    const Fade fade = fade_of(ds), *f = &fade;
    int run = 0;
    bars->count = 0;
    if (fade.left < FADE_LEAST) {
        return; /* all but one colour: the artwork alone (the bars are as faint) */
    }
    for (int y = ROWS_FROM; y <= last_row; ++y) {
        const int bar = y < last_row && differs(ds, f, BAR_PROBE_A, y) && differs(ds, f, BAR_PROBE_B, y);
        if (bar) {
            ++run;
            continue;
        }
        if (run >= BAR_ROWS_MIN && run <= KHDAYS_LOWER_BAR_ROWS && bars->count < KHDAYS_LOWER_BARS) {
            KhdaysLowerBar *b = &bars->bar[bars->count++];
            int last = BAR_SOLID, gap = 0;
            b->r0 = y - run;
            b->r1 = y;
            /* at its own size, its middle where the enlarged artwork's row of it is */
            b->out_y = (float)(b->r0 + b->r1) / 2.0f * zoom - (float)run / 2.0f;
            for (int x = BAR_WORDS_FROM; x < BAR_W; ++x) {
                int letter = 0;
                for (int r = b->r0 + 2; r < b->r1 - 2 && !letter; ++r) {
                    letter = stands_out(ds, f, b, x, r);
                }
                if (letter) {
                    last = x > last ? x : last;
                    gap = 0;
                } else if (++gap > BAR_WORDS_GAP && x > BAR_SOLID) {
                    break;
                }
            }
            b->words = last + BAR_WORDS_AFTER < BAR_W ? last + BAR_WORDS_AFTER : BAR_W;
            for (int r = b->r0; r < b->r1; ++r) {
                for (int x = 0; x < BAR_W; ++x) {
                    const uint32_t c = at(ds, x, r);
                    int word = stands_out(ds, f, b, x, r);
                    if (!word && r < b->r1 - 1 && white(f, c, LETTER_FILL)) {
                        for (int j = -1; j <= 1 && !word; ++j) {
                            for (int i = -1; i <= 1 && !word; ++i) {
                                word = stands_out(ds, f, b, x + i, r + j);
                            }
                        }
                    }
                    b->kind[r - b->r0][x] =
                        (uint8_t)(word ? KIND_WORD : c == artwork(ds, x, r) ? KIND_ARTWORK : KIND_BAR);
                }
            }
        }
        run = 0;
    }
}

/* The bar under (ox, oy) of the taller picture, and its pixel there; NULL when none is. */
static const KhdaysLowerBar *bar_at(const KhdaysLowerBars *bars, float ox, float oy, float *by)
{
    if (ox >= (float)BAR_W) {
        return NULL;
    }
    for (int i = 0; i < bars->count; ++i) {
        const KhdaysLowerBar *b = &bars->bar[i];
        const float y = (float)b->r0 + (oy - b->out_y);
        if (y >= (float)b->r0 && y < (float)b->r1) {
            *by = y;
            return b;
        }
    }
    return NULL;
}

/* Until the artwork's rows come: the DS's screen at the top, the band longer under it in its own grey. */
static int map_band(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    (void)p;
    if (oy < (float)H) {
        *sx = ox;
        *sy = oy;
    } else {
        *sx = (float)TITLE_PLAIN_X + 0.5f;
        *sy = (float)TITLE_TEXT + 0.5f;
    }
    return 1;
}

/* The band at the bottom at its own size; a bar at the left edge at its own size (its fading end is blended
 * over this, khdays_lower_title_blend); the artwork enlarged from its column `left`, without the sprites where
 * the rows asked again have it. */
static int map_title(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    float by;
    if (p->row_count == 0) {
        return map_band(p, ox, oy, sx, sy);
    }
    if (oy >= p->out_h - (float)(H - TITLE_FOOT)) {
        *sx = ox;
        *sy = oy - p->extra;
        return 1;
    }
    if (bar_at(&p->bars, ox, oy, &by) != NULL) {
        *sx = ox;
        *sy = by;
        return 1;
    }
    *sx = ox / p->bars.zoom + p->bars.left;
    *sy = oy / p->bars.zoom;
    if (*sy >= (float)ROWS_FROM && *sy < (float)ROWS_USED_TO) {
        *sy += (float)KHDAYS_LOWER_ROWS;
    }
    return 1;
}

int khdays_lower_title_place(const uint32_t *ds, int ds_rows, KhdaysLowerPlace *place, int *key)
{
    const float zoom = ((float)TITLE_FOOT + place->extra) / (float)TITLE_FOOT;
    place->map = map_title;
    place->row0 = ROWS_FROM;
    place->row_count = ROWS_COUNT;
    place->layers_off = LAYER_OBJ;
    place->rows_optional = 1; /* the band longer under the screen until they come */
    place->bars.count = 0;
    place->bars.zoom = zoom;
    place->bars.left = (float)TITLE_RIGHT - (float)W / zoom;
    place->bars.row0 = ROWS_FROM;
    *key = 0;
    if (ds_rows >= H + ROWS_COUNT - ROWS_SHORT) {
        /* (rows of another screen's asking measure nothing true: lower_layout.c lays the band out then) */
        const int there = ds_rows - H < ROWS_COUNT ? ds_rows - H : ROWS_COUNT;
        measure(ds, ROWS_FROM + there, zoom, &place->bars);
        for (int i = 0; i < place->bars.count; ++i) {
            *key = *key * 31 + place->bars.bar[i].r0 * 256 + place->bars.bar[i].r1;
        }
    }
    return 1;
}

void khdays_lower_title_blend(const KhdaysLowerBars *bars, const KhdaysLowerPicture *picture, int width, int height,
                              uint8_t *out, int pitch)
{
    const float scale = (float)width / (float)W; /* display pixels a DS dot (a display taller than 4:3) */
    const float src = (float)picture->width / (float)W;
    const int over_rows = picture->overscan != NULL ? picture->overscan_rows : 0;
    for (int i = 0; i < bars->count; ++i) {
        const KhdaysLowerBar *b = &bars->bar[i];
        const int y0 = (int)floorf(b->out_y * scale), y1 = (int)ceilf((b->out_y + (float)(b->r1 - b->r0)) * scale);
        const int x0 = (int)((float)BAR_SOLID * scale), x1 = (int)ceilf((float)BAR_W * scale);
        for (int y = y0 < 0 ? 0 : y0; y < y1 && y < height; ++y) {
            const float oy = ((float)y + 0.5f) / scale;
            const float by = (float)b->r0 + (oy - b->out_y);
            const int row = (int)by;
            uint32_t *dst = (uint32_t *)(out + (size_t)y * (size_t)pitch);
            if (by < (float)b->r0 || row >= b->r1) {
                continue;
            }
            for (int x = x0; x < x1 && x < width; ++x) {
                const float ox = ((float)x + 0.5f) / scale;
                const int col = (int)ox;
                const int kind = col < BAR_W ? b->kind[row - b->r0][col] : KIND_ARTWORK;
                /* the artwork of this place, and of where the bar was: both from the rows without the sprites */
                const float ax = ox / bars->zoom + bars->left, av = oy / bars->zoom;
                const int new_y = (int)((av - (float)bars->row0) * src), old_y = (int)((by - (float)bars->row0) * src);
                const int new_x = (int)(ax * src), old_x = (int)(ox * src), bar_y = (int)(by * src);
                const uint8_t *s, *a_new, *a_old;
                uint8_t *d = (uint8_t *)&dst[x];
                int through;
                if (col >= BAR_W || col < b->words || kind == KIND_WORD) {
                    continue; /* the bar as it is (the map's copy) */
                }
                if (new_y < 0 || new_y >= over_rows || old_y < 0 || old_y >= over_rows || new_x >= picture->width ||
                    old_x >= picture->width || bar_y >= picture->height) {
                    continue;
                }
                a_new = picture->overscan + (size_t)new_y * (size_t)picture->overscan_pitch + (size_t)new_x * 4u;
                if (kind == KIND_ARTWORK) {
                    memcpy(d, a_new, 4); /* the artwork drawn over the bar where it was: not the bar's */
                    continue;
                }
                s = picture->rgba + (size_t)bar_y * (size_t)picture->pitch + (size_t)old_x * 4u;
                a_old = picture->overscan + (size_t)old_y * (size_t)picture->overscan_pitch + (size_t)old_x * 4u;
                through = row == b->r1 - 1 ? shows_through(LINE_FULL, LINE_FROM, LINE_TO, col)
                                           : shows_through(BODY_FULL, BODY_FROM, BODY_TO, col);
                for (int k = 0; k < 3; ++k) {
                    const int v = (int)s[k] + through * ((int)a_new[k] - (int)a_old[k]) / 256;
                    d[k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
                }
                d[3] = s[3];
            }
        }
    }
}
