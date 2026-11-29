/* The title on a taller second display (lower_screens.h, docs/LOWER_DISPLAY.md): its artwork enlarged until
 * it is as tall as the display, the white of its left side left out so that nobody on it is, and the menu's
 * bars at the left edge at their own size.
 *
 * The bars are sprites with the artwork painted into them (136 x 24 each: a bar is see-through, and fades out
 * to the right over what lies behind it), so a bar cannot be moved as it is: it would show the artwork of where
 * it was. The renderer composes the rows again without the sprites (the artwork alone: gfx_render.h
 * khdays_gfx_render_set_lower_rows), and each pixel of a bar is drawn as it would be over the artwork of its new
 * place: its own colour, with the artwork's change behind it by as much as the bar lets through there and by as
 * little as the pixel is its words' (khdays_lower_title_blend). */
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
/* (these three as the others: the picture not faded) */
#define MODEL_OFF 12       /* a pixel is the bar alone within this of what that would be (the colours are 5 bits) ... */
#define MODEL_PAINTED 64   /* ... and as much more as the artwork under it differs from the artwork beside it, this
                            * at most, where it shows through whole: painted into the bar in the bar's own few
                            * colours, the artwork's detail is not quite the artwork's */
#define MODEL_ROOM 24      /* a letter's share is told with this much between the bar alone and white, or black */
#define SHADOW 24          /* a letter's shadow: this much of a pixel at least (of KEEP_ALL) */
#define FADE_WHITE_Y 178   /* the artwork's white over the band, at its left end */
#define FADE_FULL 363      /* how far that white is from the band's grey (the channels' sum), the picture not faded */
#define FADE_LEAST 32      /* fainter than this of FADE_FULL in 256ths, no bar is looked for */

/* How much of what is behind a bar shows through it at each column, measured on the game's frames (the same in
 * every language and menu), in 256ths: its body a fifth as far as column 25, then a step of 0.08 more from each
 * of BODY_STEPS (all of it from 130); its bottom line none as far as 84, then a fifteenth more from each of
 * LINE_STEPS. */
#define BODY_LEAST 51
#define BODY_STEP_COUNT 10
#define LINE_STEP 17
static const uint8_t BODY_STEPS[BODY_STEP_COUNT] = {26, 59, 78, 85, 91, 97, 103, 109, 116, 130};
static const uint8_t LINE_STEPS[] = {85, 90, 95, 99, 103, 106, 109, 113, 117, 120, 124, 127, 132};
#define OWN_LAST 108 /* a bar's own colour is told as far as this column: too much shows through after it */

/* KhdaysLowerBar.keep: how much of a pixel is its words' (their white, their shadow: drawn as they are), the
 * rest the bar's body over the artwork; or the artwork's own (drawn over the bar where it was). */
#define KEEP_ALL 128
#define KEEP_ARTWORK 255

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
    uint32_t white, band;
} Fade;

static Fade fade_of(const uint32_t *ds)
{
    Fade f;
    int d;
    f.white = at(ds, 0, FADE_WHITE_Y);
    f.band = at(ds, 0, TITLE_FOOT);
    d = sum(f.white) - sum(f.band);
    d = d < 0 ? -d : d;
    f.left = d >= FADE_FULL ? 256 : d * 256 / FADE_FULL;
    return f;
}

static int differs(const uint32_t *ds, const Fade *f, int x, int y)
{
    const int d = sum(at(ds, x, y)) - sum(artwork(ds, x, y)), least = BAR_DIFFERS * f->left / 256;
    return d > least || d < -least;
}

/* How much of the artwork shows through bar `b`'s pixel at column x of row y (its last row its line). */
static int shows_through(const KhdaysLowerBar *b, int x, int y)
{
    int n = 0;
    if (y == b->r1 - 1) {
        while (n < (int)sizeof(LINE_STEPS) && x >= LINE_STEPS[n]) {
            ++n;
        }
        return n * LINE_STEP;
    }
    while (n < BODY_STEP_COUNT && x >= BODY_STEPS[n]) {
        ++n;
    }
    return BODY_LEAST + n * (256 - BODY_LEAST) / BODY_STEP_COUNT;
}

static int channel(uint32_t c, int k)
{
    return k == 0 ? red(c) : k == 1 ? green(c) : blue(c);
}

/* As white as the artwork's white, a step of the DS's colours at most from it (less as the picture is faded). */
static int white(const Fade *f, uint32_t c)
{
    const int step = 8 * f->left / 256;
    return red(c) >= red(f->white) - step && green(c) >= green(f->white) - step && blue(c) >= blue(f->white) - step;
}

/* The faded picture's black, channel k: as far under its white as the band's grey is, by what black is under
 * the artwork's white for the band's (FADE_FULL a third a channel). */
static int black(const Fade *f, int k)
{
    const int w = channel(f->white, k), v = w - (w - channel(f->band, k)) * 255 / (FADE_FULL / 3);
    return v < 0 ? 0 : v;
}

/* What bar `b` alone would be at (x, y), channel k: its own colour at that column over the artwork, by what it
 * lets through there. Its own colour (the lit bar's changes along it) from its rows no letter reaches, its
 * first and the one over its line, less the artwork they let through. */
static int alone(const uint32_t *ds, const KhdaysLowerBar *b, int x, int y, int k)
{
    const int t = shows_through(b, x, y), a = channel(artwork(ds, x, y), k);
    int own;
    if (y == b->r1 - 1) {
        own = channel(at(ds, 1, y), k); /* the line: nothing shows through its left end */
    } else {
        const int plain[2] = {b->r0, b->r1 - 2}, from = x < OWN_LAST ? x : OWN_LAST, told = shows_through(b, from, y);
        own = 0;
        for (int i = 0; i < 2; ++i) {
            own += (channel(at(ds, from, plain[i]), k) * 256 - told * channel(artwork(ds, from, plain[i]), k)) /
                   (256 - told);
        }
        own /= 2;
        own = own < 0 ? 0 : own > 255 ? 255 : own;
    }
    return ((256 - t) * own + t * a) / 256;
}

/* How far the artwork at (x, y) is from the artwork beside it, over it and under it, channel k: MODEL_PAINTED
 * at most (less as the picture is faded, as the artwork is). */
static int detail(const uint32_t *ds, const Fade *f, int x, int y, int k)
{
    const int a = channel(artwork(ds, x, y), k), cap = MODEL_PAINTED * f->left / 256;
    int most = 0;
    for (int i = 0; i < 4; ++i) {
        const int nx = x + (i == 0) - (i == 1), ny = y + (i == 2) - (i == 3);
        if (nx >= 0 && nx < W && ny >= ROWS_FROM && ny < ROWS_FROM + ROWS_COUNT - ROWS_SHORT) {
            const int d = channel(artwork(ds, nx, ny), k) - a;
            most = d > most ? d : -d > most ? -d : most;
        }
    }
    return most < cap ? most : cap;
}

/* How much of the pixel at (x, y) of bar `b` is its words' (of KEEP_ALL): how far it is from the bar alone
 * towards white (a letter's face) or black (its shadow: `dark`), the channel that says most. 0 where neither
 * can be told (the bar alone as white as a letter, where it fades over the picture's white). */
static int share(const uint32_t *ds, const Fade *f, const KhdaysLowerBar *b, int x, int y, int *dark)
{
    const uint32_t c = at(ds, x, y);
    int most = 0;
    *dark = 0;
    for (int k = 0; k < 3; ++k) {
        const int v = channel(c, k), e = alone(ds, b, x, y, k), w = channel(f->white, k), d = black(f, k);
        const int off = MODEL_OFF * f->left / 256 + detail(ds, f, x, y, k) * shows_through(b, x, y) / 256;
        const int room = MODEL_ROOM * f->left / 256 + 1;
        if (v > e + off && w - e >= room && (v - e) * KEEP_ALL / (w - e) > most) {
            most = (v - e) * KEEP_ALL / (w - e);
            *dark = 0;
        } else if (v < e - off && e - d >= room && (e - v) * KEEP_ALL / (e - d) > most) {
            most = (e - v) * KEEP_ALL / (e - d);
            *dark = 1;
        }
    }
    return most > KEEP_ALL ? KEEP_ALL : most;
}

/* The bars of this frame: their rows (before `last_row`, as far as the artwork's rows are there) and what each
 * pixel is. */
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
            uint8_t shadow[KHDAYS_LOWER_BAR_ROWS + 2][BAR_W + 3]; /* a row and a column of none around, two columns after */
            KhdaysLowerBar *b = &bars->bar[bars->count++];
            b->r0 = y - run;
            b->r1 = y;
            /* at its own size, its middle where the enlarged artwork's row of it is */
            b->out_y = (float)(b->r0 + b->r1) / 2.0f * zoom - (float)run / 2.0f;
            memset(shadow, 0, sizeof(shadow));
            for (int r = b->r0; r < b->r1; ++r) {
                for (int x = 0; x < BAR_W; ++x) {
                    int dark;
                    const int keep = share(ds, f, b, x, r, &dark);
                    /* (a letter's white on the picture's white is the artwork's colour too) */
                    b->keep[r - b->r0][x] = (uint8_t)(keep == 0 && at(ds, x, r) == artwork(ds, x, r) ? KEEP_ARTWORK : keep);
                    shadow[r - b->r0 + 1][x + 1] = (uint8_t)(dark && keep >= SHADOW);
                }
            }
            /* a letter's face where the bar alone is as light (the face is grey at its top, white at its foot,
             * and the bar fades over the picture's white): the pixels its shadow lies under and to the right of,
             * a stroke one dot thick lying and two standing -- a shadow as long as a stroke, two dots at least
             * (one alone is a stroke's end's, beside the letter), unless the pixel is a letter's white itself,
             * whiter than the bar is until its last columns */
            for (int r = b->r0; r < b->r1 - 1; ++r) {
                for (int x = 0; x < BAR_W; ++x) {
                    const uint8_t *here = shadow[r - b->r0 + 1] + x + 1, *over = shadow[r - b->r0] + x + 1,
                                  *under = shadow[r - b->r0 + 2] + x + 1;
                    const int lying = under[0] && (under[-1] || under[1]);
                    const int standing = (here[1] && (over[1] || under[1])) || (here[2] && (over[2] || under[2]));
                    const int beside = here[1] || here[2] || under[0] || under[1] || under[2];
                    if (!here[0] && (lying || standing || (beside && white(f, at(ds, x, r))))) {
                        b->keep[r - b->r0][x] = KEEP_ALL;
                    }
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

/* The band at the bottom at its own size; a bar at the left edge at its own size (the artwork of its new place
 * is blended into this, khdays_lower_title_blend); the artwork enlarged from its column `left`, without the sprites where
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
        const int x0 = 0, x1 = (int)ceilf((float)BAR_W * scale);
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
                const int keep = col < BAR_W ? b->keep[row - b->r0][col] : KEEP_ALL;
                /* the artwork of this place, and of where the bar was: both from the rows without the sprites */
                const float ax = ox / bars->zoom + bars->left, av = oy / bars->zoom;
                /* (the bar's pixel and the artwork under it at the middle of the same DS dot, however each was scaled) */
                const int new_y = (int)((av - (float)bars->row0) * src);
                const int old_y = (int)(((float)(row - bars->row0) + 0.5f) * src);
                const int new_x = (int)(ax * src), old_x = (int)(((float)col + 0.5f) * src);
                const int bar_y = (int)(((float)row + 0.5f) * src);
                const uint8_t *s, *a_new, *a_old;
                uint8_t *d = (uint8_t *)&dst[x];
                int through;
                if (keep == KEEP_ALL) {
                    continue; /* its words as they are (the map's copy) */
                }
                if (new_y < 0 || new_y >= over_rows || old_y < 0 || old_y >= over_rows || new_x < 0 ||
                    new_x >= picture->width ||
                    old_x >= picture->width || bar_y >= picture->height) {
                    continue;
                }
                a_new = picture->overscan + (size_t)new_y * (size_t)picture->overscan_pitch + (size_t)new_x * 4u;
                if (keep == KEEP_ARTWORK) {
                    memcpy(d, a_new, 4); /* the artwork drawn over the bar where it was: not the bar's */
                    continue;
                }
                s = picture->rgba + (size_t)bar_y * (size_t)picture->pitch + (size_t)old_x * 4u;
                a_old = picture->overscan + (size_t)old_y * (size_t)picture->overscan_pitch + (size_t)old_x * 4u;
                through = shows_through(b, col, row);
                for (int k = 0; k < 3; ++k) {
                    const int v = (int)s[k] + (KEEP_ALL - keep) * through * ((int)a_new[k] - (int)a_old[k]) /
                                                  (KEEP_ALL * 256);
                    d[k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
                }
                d[3] = s[3];
            }
        }
    }
}
