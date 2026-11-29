/* lower_screens.h: the screens, each told by a few of its pixels (what holds while the game dims it too)
 * and laid out as docs/LOWER_DISPLAY.md shows. Rows and columns are the DS's; `extra` is how many rows the
 * taller picture has past the DS's 192. */
#include "lower_screens.h"
#include "lower_layout.h"
#include "lower_pixels.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The first row from `from` on that is one colour across, brighter than `min_sum` (a divider), or -1. */
static int divider(const uint32_t *ds, int from, int min_sum)
{
    for (int y = from; y < H; ++y) {
        if (sum(at(ds, 0, y)) > min_sum && uniform_row(ds, y)) {
            return y;
        }
    }
    return -1;
}
#define ICON_GREEN 40 /* the icons' green, dimmed too */

/* Mission Mode's L and R icons in the top corners: green, also dimmed under a dialog. */
static int green_icon(uint32_t c)
{
    return green(c) >= ICON_GREEN && green(c) > 2 * red(c) && green(c) > 2 * blue(c);
}
static int tab_icons(const uint32_t *ds)
{
    return green_icon(at(ds, 4, 6)) && green_icon(at(ds, 247, 6));
}

/* --- The field's INFORMATION panel (and the pause's, dimmed) ------------------------------------ */

#define FIELD_TOP 28    /* the header and the objective's line above */
#define FIELD_FOOT 148  /* the mission's bar (or the day's) from here */
#define FIELD_SIDE_L 24 /* the emblem pattern beside the panel */
#define FIELD_SIDE_R 232
#define FIELD_PATTERN 48 /* its height */
#define FIELD_BOXES 64   /* the boxes' rows from here ... */
#define FIELD_BOTTOM 140 /* ... to the panel's lower edge */
#define FIELD_PLAIN 100  /* a row of the panel's white beside the boxes */
#define TARGET_X0 32     /* the target's picture box */
#define TARGET_X1 97
#define TARGET_IN0 67
#define TARGET_IN1 137
#define TARGET_PLAIN 70 /* a row of its black */
#define MAP_X0 100      /* the map's box, its frame */
#define MAP_X1 232
#define MAP_IN_X0 104 /* inside the frame */
#define MAP_IN_X1 224
#define MAP_IN0 56
#define MAP_IN1 136
#define FIELD_ROWS_MAX 128 /* the extra rows the renderer composes at most (gfx_render.h KHDAYS_ROWS_MAX) */
#define FIELD_EDGE 30      /* the panel's top edge, lilac */
#define FIELD_EDGE_MIN 8   /* its red, dimmed too (a mission fading in from black) */
#define FIELD_EDGE_TINT 2  /* its red and blue alike */
#define FIELD_WHITE_MIN 24 /* the line under the objective, dimmed too */
#define FIELD_PANEL_MIN 24 /* the panel's white beside its lilac edge, fading in too */
#define FIELD_EDGE_OF 100  /* the edge as a part of that white, in hundredths: 58 to 61 as seen */
#define FIELD_EDGE_OF0 50
#define FIELD_EDGE_OF1 70

/* The panel's lilac top edge across row 30 and its white beside the boxes: there while the header is
 * still sliding in as a mission starts. */
static int field_panel(const uint32_t *ds)
{
    const uint32_t edge = at(ds, 128, FIELD_EDGE), plain = at(ds, 30, FIELD_PLAIN);
    /* the lilac's tint is lost when the game dims it (150, 142, 150 to 77 x 3): as bright against the white */
    return red(edge) >= FIELD_EDGE_MIN && red(edge) >= green(edge) && blue(edge) >= green(edge) &&
           abs(red(edge) - blue(edge)) <= FIELD_EDGE_TINT && at(ds, 40, FIELD_EDGE) == edge &&
           at(ds, 220, FIELD_EDGE) == edge && grey(plain) && red(plain) >= FIELD_PANEL_MIN &&
           at(ds, 220, FIELD_PLAIN) == plain && red(edge) * FIELD_EDGE_OF >= red(plain) * FIELD_EDGE_OF0 &&
           red(edge) * FIELD_EDGE_OF <= red(plain) * FIELD_EDGE_OF1;
}

static int tell_field(const uint32_t *ds)
{
    const uint32_t line = at(ds, 128, 23);
    return (grey(line) && red(line) >= FIELD_WHITE_MIN && uniform_row(ds, 23) && at(ds, 30, 100) == line &&
            sum(at(ds, 128, 14)) < 60) ||
           field_panel(ds);
}

static int map_field(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    const float e = p->extra;
    *sx = ox;
    if (oy < FIELD_TOP) {
        *sy = oy;
    } else if (oy >= FIELD_FOOT + e) {
        *sy = oy - e;
    } else if (ox < FIELD_SIDE_L || ox >= FIELD_SIDE_R) {
        float y = oy;
        while (y >= FIELD_FOOT) {
            y -= FIELD_PATTERN;
        }
        *sy = y;
    } else if (ox >= MAP_X0 && ox < MAP_X1) {
        /* the map's box grows both ways, the map kept in its middle */
        const float m = oy - e / 2.0f;
        if (oy < MAP_IN0) {
            *sy = oy;
        } else if (oy >= MAP_IN1 + e) {
            *sy = oy - e;
        } else if (m >= MAP_IN0 && m < MAP_IN1) {
            *sy = m;
        } else if (ox < MAP_IN_X0 || ox >= MAP_IN_X1) {
            *sy = FIELD_PLAIN;
        } else if (p->row_count > 0 && m >= (float)p->row0 && m < (float)(p->row0 + p->row_count)) {
            *sy = (float)KHDAYS_LOWER_ROWS + m; /* the map's layer alone above and below the box: the room's map */
        } else {
            *sy = m < MAP_IN0 ? (float)MAP_IN0 : (float)(MAP_IN1 - 1);
        }
    } else if (oy < FIELD_BOXES) {
        *sy = oy;
    } else if (oy >= FIELD_BOTTOM + e) {
        *sy = oy - e;
    } else if (ox >= TARGET_X0 && ox < TARGET_X1) {
        const float m = oy - e / 2.0f;
        *sy = oy < TARGET_IN0                       ? oy
              : oy >= TARGET_IN1 + e                ? oy - e
              : (m >= TARGET_IN0 && m < TARGET_IN1) ? m
                                                    : (float)TARGET_PLAIN;
    } else {
        *sy = FIELD_PLAIN;
    }
    return 1;
}

/* --- Zoomed screens: the save list, the characters ---------------------------------------------- */

#define LOAD_TOP 16
#define LOAD_BLUE 2 /* the header line's blue over its red, at the least */
#define LOAD_ZOOM 1.17f
#define LOAD_LINE_BLUE 103 /* the header line's blue, undimmed */
#define LOAD_DIVIDER 49    /* a channel of the divider (66) over the rows above it (33 at most), undimmed */
#define LOAD_CX 130.5f
#define CHARS_TOP 24
#define CHARS_ZOOM_MAX 1.2f
#define CHARS_FREE 4      /* DS columns kept free beside the grid */
#define CHARS_EDGE 90     /* a grid pixel differs this much (summed) from the backdrop at column 2, undimmed */
#define CHARS_LINE 176    /* the white line over the help */
#define CHARS_LINE_OVER 4 /* it brighter than the backdrop this many times, through a fade to black */
#define CHARS_LINE_MIN 24
#define CHARS_LINE_NEAR 600 /* no row above it from 170 nearly as bright: this much of 765 at full brightness */
#define CHARS_STRIPES 4     /* the backdrop's stripes repeat every this many rows */
#define DIVIDER_SUM 150
#define LINE_SUM 300        /* the white line under a page, dimmed under a dialog too */
#define DARK_SUM 150        /* the characters' title band */
#define CHARS_TITLE_BAND 20 /* a row of it black under the title */

static int tell_load(const uint32_t *ds)
{
    const uint32_t c = at(ds, 128, 14);
    /* row 15 black, the blue line above it: through a fade to black or to white the black stays no redder
     * than the blue line and the line stays blue */
    return uniform_row(ds, 14) && blue(c) > red(c) + LOAD_BLUE && grey(at(ds, 128, 15)) &&
           red(at(ds, 128, 15)) <= red(c);
}

/* The title's black band under "Select a Character" (the multiplayer groups' page shares the rest). */
static int characters_title(const uint32_t *ds)
{
    return sum(at(ds, 64, CHARS_TITLE_BAND)) == 0 && sum(at(ds, 100, CHARS_TITLE_BAND)) == 0;
}

/* The white line over the help, dimmed too: a grey row far brighter than the backdrop. */
static int characters_line(const uint32_t *ds)
{
    const uint32_t c = at(ds, 0, CHARS_LINE);
    return uniform_row(ds, CHARS_LINE) && grey(c) && sum(c) >= CHARS_LINE_MIN &&
           sum(c) > CHARS_LINE_OVER * sum(at(ds, 2, H / 2)) &&
           divider(ds, 170, sum(c) * CHARS_LINE_NEAR / (3 * 255)) == CHARS_LINE;
}

static int tell_characters(const uint32_t *ds)
{
    return characters_line(ds) && !tab_icons(ds) && sum(at(ds, 128, 4)) < DARK_SUM && characters_title(ds);
}

/* --- Multiplayer's groups: the list and Create a Group on the striped backdrop, over the help's line ---- */

#define GROUPS_STRIPE_X 128 /* a column of the backdrop over the list's box ... */
#define GROUPS_STRIPE_ROWS 12 /* ... its stripes looked at down these rows from the top */
#define GROUPS_BOX_LEFT 42    /* the list's box: its light left edge, its inside from GROUPS_BOX_IN ... */
#define GROUPS_BOX_IN 46
#define GROUPS_BOX_RIGHT 210  /* ... to here, then its shadow ... */
#define GROUPS_BOX_SHADOW 214
#define GROUPS_BOX_BOTTOM 128 /* ... and under its last row */
#define GROUPS_BOX_UNDER 133
#define GROUPS_BOX_Y0 100     /* rows of its sides clear of the list's entries */
#define GROUPS_BOX_Y1 124

/* The characters' line over the help and their dark top, without their title: the striped backdrop from the
 * first row on instead (two shades, CHARS_STRIPES a period) and the list's box on it, in a fade too (but its
 * last steps before black, where the stripes' two shades are one). */
static int tell_groups(const uint32_t *ds)
{
    if (!characters_line(ds) || tab_icons(ds) || sum(at(ds, 128, 4)) >= DARK_SUM || characters_title(ds)) {
        return 0;
    }
    for (int y = 0; y < GROUPS_STRIPE_ROWS; ++y) {
        const uint32_t c = at(ds, GROUPS_STRIPE_X, y);
        if (!grey(c) || !uniform_span(ds, y, GROUPS_STRIPE_X - 8, GROUPS_STRIPE_X + 8) ||
            c != at(ds, GROUPS_STRIPE_X, y + CHARS_STRIPES)) {
            return 0;
        }
    }
    if (at(ds, GROUPS_STRIPE_X, 0) == at(ds, GROUPS_STRIPE_X, CHARS_STRIPES / 2)) {
        return 0;
    }
    /* the list's box: its left edge lighter than its inside, its shadow darker, beside it and under it */
    for (int y = GROUPS_BOX_Y0; y <= GROUPS_BOX_Y1; y += GROUPS_BOX_Y1 - GROUPS_BOX_Y0) {
        const uint32_t inside = at(ds, GROUPS_BOX_IN, y);
        if (!grey(inside) || at(ds, GROUPS_BOX_RIGHT, y) != inside || sum(at(ds, GROUPS_BOX_LEFT, y)) <= sum(inside) ||
            sum(at(ds, GROUPS_BOX_SHADOW, y)) >= sum(inside)) {
            return 0;
        }
    }
    return sum(at(ds, GROUPS_STRIPE_X, GROUPS_BOX_UNDER)) < sum(at(ds, GROUPS_STRIPE_X, GROUPS_BOX_BOTTOM));
}

#define ZOOM_BACKDROP_ON 2 /* a place's `split`: the rows left take the enlarged backdrop, going on (1: at its own size) */

static int map_zoom(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    const float mid_out = ((float)p->top + (float)p->foot + p->extra) / 2.0f;
    const float mid_src = ((float)p->top + (float)p->foot) / 2.0f;
    if (oy < (float)p->top) {
        *sx = ox;
        *sy = oy;
        return 1;
    }
    if (oy >= (float)p->foot + p->extra) {
        *sx = ox;
        *sy = oy - p->extra;
        return 1;
    }
    *sx = p->cx + (ox - KHDAYS_LOWER_DS_W / 2.0f) / p->zoom;
    *sy = mid_src + (oy - mid_out) / p->zoom;
    if (*sy >= (float)p->top && *sy < (float)p->foot) {
        return 1;
    }
    if (p->split == 0) {
        return 0; /* the save list: black around it */
    }
    if (p->split == ZOOM_BACKDROP_ON) {
        /* New Game: the enlarged backdrop goes on past its rows, its stripes in step with the rows beside them */
        const int past = (int)floorf(*sy) - p->top;
        *sy = (float)(p->top + (past % CHARS_STRIPES + CHARS_STRIPES) % CHARS_STRIPES) + 0.5f;
        return 1;
    }
    /* the characters: the striped backdrop above the grid, again */
    *sx = ox;
    *sy = (float)(p->top + (int)oy % CHARS_STRIPES);
    return 1;
}

/* --- New Game: the difficulty's panel on its backdrop, the header over it, the text box under it ------ */

#define NEW_HEAD_LINE 14   /* the header's red line across; the row under it black */
#define NEW_TOP 16         /* the striped backdrop and the panel on it from here ... */
#define NEW_FOOT 136       /* ... to the divider over the text box (the help's lines, or Yes and No) */
#define NEW_DIVIDER 4      /* the divider's rows: each one grey across, none lighter than the one above */
#define NEW_ZOOM_MAX 1.2f  /* the panel no larger than the characters' grid */
#define NEW_RED_MIN 8      /* the line's red, dimmed too */

/* The header's red line over a black row, and the divider's rows of grey down to black. Through its fades too --
 * in from black, out to white once a game starts: its black is then the grey `ground` of the row under the
 * line, and the colours are compared by what they have over it (the card's few steps of a dark red keep less
 * than twice its blue: red over green and half the blue is asked). */
static int tell_new_game(const uint32_t *ds)
{
    const uint32_t line = at(ds, 0, NEW_HEAD_LINE), ground = at(ds, 0, NEW_HEAD_LINE + 1);
    const int r = red(line) - red(ground), g = green(line) - green(ground), b = blue(line) - blue(ground);
    if (!uniform_row(ds, NEW_HEAD_LINE) || !uniform_row(ds, NEW_HEAD_LINE + 1) || !grey(ground) || r < NEW_RED_MIN ||
        g < 0 || b < 0 || 2 * r <= 2 * g + b || r <= b) {
        return 0;
    }
    for (int i = 0; i < NEW_DIVIDER; ++i) {
        const uint32_t c = at(ds, 0, NEW_FOOT + i);
        if (!uniform_row(ds, NEW_FOOT + i) || !grey(c) || sum(c) <= sum(ground) ||
            (i > 0 && sum(c) > sum(at(ds, 0, NEW_FOOT + i - 1)))) {
            return 0;
        }
    }
    return sum(at(ds, 0, NEW_FOOT + NEW_DIVIDER - 1)) < sum(at(ds, 0, NEW_FOOT)) &&
           at(ds, 0, NEW_FOOT + NEW_DIVIDER) == ground && at(ds, W - 1, NEW_FOOT + NEW_DIVIDER) == ground;
}

/* --- The title: its picture and menu over the copyright line ------------------------------------------ */

#define TITLE_FOOT 180  /* the copyright line's grey band from here to the bottom */
#define TITLE_TEXT 186  /* a row of the band beside its text */
#define TITLE_WHITE 178 /* a row of the picture's white over the band, at its left edge (no menu bar so low) */

/* The DS's screen at the top as it is, and under it the picture's own white (as faded as the picture is). */
static int map_title(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    (void)p;
    if (oy < (float)H) {
        *sx = ox;
        *sy = oy;
    } else {
        *sx = 0.5f;
        *sy = (float)TITLE_WHITE + 0.5f;
    }
    return 1;
}

/* The band one grey at its corners and middle, the same grey while the title fades in or out too. */
static int tell_title(const uint32_t *ds)
{
    const uint32_t band = at(ds, 0, TITLE_FOOT);
    return grey(band) && sum(band) > 0 && at(ds, 0, H - 1) == band && at(ds, W / 2, TITLE_FOOT) == band &&
           at(ds, W / 2, TITLE_FOOT + 1) == band && at(ds, 2, TITLE_TEXT) == band &&
           sum(at(ds, 0, TITLE_WHITE)) > sum(band); /* the picture's white above it */
}

/* --- The Moogle's shop: the wall, the menu or a list over it, the help box under them ----------------- */

#define SHOP_FOOT 160     /* the help box's border across, from here to the bottom */
#define SHOP_BOX_LINE 161 /* the box's dark inside */
#define SHOP_MARGIN 8     /* the border's rounded ends left out */
#define SHOP_ICON_ROWS 15 /* the lists' L and R icons ... */
#define SHOP_ICON_COLS 16
#define SHOP_ICON_L 16 /* ... from these columns, put in the corners */
#define SHOP_ICON_R 224
#define SHOP_ICON_X 24 /* a column of each icon's green */
#define SHOP_ICON_X_R 231
#define SHOP_ICON_Y 7

/* The help box's border one colour across at its top and bottom, brown (dimmed too), its inside darker. */
static int tell_shop(const uint32_t *ds)
{
    const uint32_t border = at(ds, SHOP_MARGIN, SHOP_FOOT), inside = at(ds, SHOP_MARGIN, SHOP_BOX_LINE);
    return uniform_span(ds, SHOP_FOOT, SHOP_MARGIN, W - SHOP_MARGIN) &&
           uniform_span(ds, H - 1, SHOP_MARGIN, W - SHOP_MARGIN) && at(ds, SHOP_MARGIN, H - 1) == border &&
           red(border) > green(border) && green(border) > blue(border) && red(border) > 2 * blue(border) &&
           sum(inside) < sum(border) && red(inside) > blue(inside) && at(ds, W / 2, SHOP_BOX_LINE) == inside;
}

static int shop_icons(const uint32_t *ds)
{
    return green_icon(at(ds, SHOP_ICON_X, SHOP_ICON_Y)) && green_icon(at(ds, SHOP_ICON_X_R, SHOP_ICON_Y));
}

/* Above the help box all enlarged by the rows the display adds (the wall's pattern beside it left out);
 * the lists' L and R icons at their own size in the corners; the help box at its own size below. */
static int map_shop(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    const float foot = (float)SHOP_FOOT + p->extra;
    if (oy >= foot) {
        *sx = ox;
        *sy = oy - p->extra;
    } else if (p->split && oy < SHOP_ICON_ROWS && ox < SHOP_ICON_COLS) {
        *sx = ox + SHOP_ICON_L;
        *sy = oy;
    } else if (p->split && oy < SHOP_ICON_ROWS && ox >= (float)(W - SHOP_ICON_COLS)) {
        *sx = ox - (float)(W - SHOP_ICON_COLS) + SHOP_ICON_R;
        *sy = oy;
    } else {
        *sx = (float)W / 2.0f + (ox - (float)W / 2.0f) / p->zoom;
        *sy = oy / p->zoom;
    }
    return 1;
}

/* --- The camp's status panel ---------------------------------------------------------------------- */

#define STATUS_SPLIT 72 /* the red panel's columns, then the stats' */

static int tell_status(const uint32_t *ds)
{
    const uint32_t panel = at(ds, 30, 96), stats = at(ds, 150, 100);
    /* (dimmed as the menu closes too) */
    return red(panel) > 2 * green(panel) && red(panel) >= 8 && at(ds, 60, 100) == panel && grey(stats) &&
           red(stats) >= 3 && red(stats) <= 60 && red(stats) < red(panel) && sum(at(ds, 100, 120)) == 0;
}

/* --- A mission's summary ---------------------------------------------------------------------------- */

#define SUM_LEFT 8 /* the card, tabs and page span these columns ... */
#define SUM_RIGHT 248
#define SUM_FOOT 168        /* ... above the scanline band, the white line and Embark / Back */
#define SUM_SCAN 4          /* the band's scanlines, to fill above it */
#define SUM_TRACK 216       /* the scroll track from here */
#define SUM_TRACK_TOP 60    /* a row of it plain, looked for from here (the thumb moves) */
#define SUM_TRACK_END 146   /* its lower end (the down arrow) from here */
#define SUM_LINE0 144       /* one ruled line of the page, added under the last ... */
#define SUM_LINE1 160
#define SUM_RULE 159     /* ... blank: the row under a rule (no text reaches it) to its rule */
#define SUM_ICON_ROWS 15 /* the L and R icons, at their own size */
#define SUM_ICON_COLS 16
#define SUM_CARD_LEFT 12 /* the card's red edges */
#define SUM_CARD_RIGHT 240
#define SUM_CARD_Y 24
#define SUM_CARD_RED 20  /* their red, dimmed too */
#define SUM_LINE_SUM 150 /* the white line under the page, dimmed under the dialog */
#define SUM_PAGE_MIN 12  /* the page's grey, dimmed too */

/* A point of the mission's card: red, dimmed under the Embark dialog too. */
static int card_red(uint32_t c)
{
    return red(c) >= SUM_CARD_RED && red(c) > 2 * green(c) && red(c) > 2 * blue(c);
}

/* The mission's red card, its left and right edges (Mission Mode's with the L and R icons, the story's
 * without), on every tab and under the Embark dialog. */
/* The page's colour is read in its left margin, which its text never reaches: read where the text
 * scrolls, the tell came and went with the letters passing by, and the layout with it. */
#define SUM_MARGIN 16
static int tell_summary(const uint32_t *ds)
{
    const uint32_t page = at(ds, SUM_MARGIN, 140); /* below the Embark dialog's box, dimmed with the page */
    return card_red(at(ds, SUM_CARD_LEFT, SUM_CARD_Y)) && card_red(at(ds, SUM_CARD_RIGHT, SUM_CARD_Y)) &&
           divider(ds, 170, SUM_LINE_SUM) == 176 && grey(page) && red(page) >= SUM_PAGE_MIN &&
           at(ds, SUM_MARGIN, 150) == page;
}

/* A row of the page with nothing on it, to add the line from: text scrolled to a row, repeated, is a barcode. */
static int summary_blank_row(const uint32_t *ds)
{
    for (int k = 0; k < SUM_LINE0 - SUM_TRACK_TOP; ++k) {
        const int y = k < SUM_RULE - SUM_LINE0 ? SUM_LINE0 + k : SUM_LINE0 - 1 - (k - (SUM_RULE - SUM_LINE0));
        int plain = 1;
        for (int x = SUM_MARGIN; x < SUM_TRACK && plain; ++x) {
            plain = at(ds, x, y) == at(ds, SUM_MARGIN, y);
        }
        if (plain) {
            return y;
        }
    }
    return SUM_LINE0;
}

static int map_summary(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    const float foot_top = p->out_h - (float)(H - SUM_FOOT);
    const float page_rows = (float)(SUM_FOOT + SUM_LINE1 - SUM_LINE0) * p->zoom;
    if (p->split && oy < SUM_ICON_ROWS && (ox < SUM_ICON_COLS || ox >= KHDAYS_LOWER_DS_W - SUM_ICON_COLS)) {
        *sx = ox;
        *sy = oy;
    } else if (oy >= foot_top) {
        *sx = ox;
        *sy = (float)SUM_FOOT + (oy - foot_top);
    } else if (oy < page_rows) {
        const float k = oy / p->zoom;
        const int row = (int)k;
        int track, added;
        *sx = (float)SUM_LEFT + ox / p->zoom;
        track = *sx >= SUM_TRACK;
        /* the added rows (the line's, the track's), copies of one plain row, at its middle (khdays_lower_map_rows);
         * the added line's rule is the rule's own */
        added = track ? row >= SUM_TRACK_END && row < SUM_TRACK_END + (SUM_LINE1 - SUM_LINE0)
                      : row >= SUM_LINE1 && row < SUM_LINE1 + (SUM_LINE1 - SUM_LINE0) && p->rows[0][row] != SUM_RULE;
        *sy = (float)p->rows[track][row] + (added ? 0.5f : k - (float)row);
    } else {
        *sx = ox;
        *sy = (float)(SUM_FOOT + (int)oy % SUM_SCAN);
    }
    return 1;
}

/* --- A list of missions (Mission Mode's, the story's day by day) --------------------------------------- */

#define LIST_FRAME_BOTTOM 176 /* the frame's lower border from here: the list grows down to it */
#define LIST_SIDE_ROW 100     /* a row through the frame's sides and the scroll track */
#define LIST_PLAIN0 20        /* the frame's sides and the track from here (the rows they grow by: plain ones) */
#define LIST_IN_ROW0 12       /* the entries' rows from here */
#define LIST_IN0 16           /* the entries' columns (the frame leaves its own out) */
#define LIST_IN1 222
#define LIST_TRACK0 222 /* the scroll track: its rounded end moves to its new bottom */
#define LIST_TRACK1 243
#define LIST_TRACK_END 173
#define LIST_TRACK_FOOT 239 /* its lower edge where the thumb's shadow never falls */
#define LIST_THUMB_COL 232  /* a column of the track the thumb crosses */
#define LIST_SHIFT 9    /* the left margin left out: the frame's left edge on the screen's */
#define LIST_SEAM 178  /* plain from top to bottom, between the names and the crowns or challenge marks ... */
#define LIST_SEAM0 150 /* ... or the nearest column that is, on a list whose names run longer */
#define LIST_SEAM1 221
#define LIST_SEAM_LAST 190 /* ... and never past a crown or a rank (from column 193, or sooner): both then stay put */
#define LIST_BAR_LAST 217 /* ... the last column inside the selected entry's bar */
#define LIST_RANK_GAP0 171 /* ... or the first plain one of these, before a rank (they start about 175), a name */
#define LIST_RANK_GAP1 177 /* closing up to it: the first, a thick stroke of the rank's first letter being plain too */
#define LIST_SEAM_RUN 8 /* ... among this many plain columns: wider than a gap between letters or words */
#define LIST_SEAM_GAP 4 /* ... or, the row's rank close after a long name, this many: wider than between letters */
#define LIST_MARKS0 208 /* a challenge's marks reach these columns; a crown or a rank stops short of them */
#define LIST_MARKS1 212
#define LIST_MARKS_SEAM 180 /* ... and a row of them repeats this one, before them; a name's row, reaching here, not */
#define LIST_MARKS_FROM 176 /* ... which is plain from here on up to them on a row with neither */
#define LIST_MARKS_TO 183
#define LIST_WIDEN 20 /* ... repeated: the frame's right edge (244) on the screen's */
#define LIST_ARROW0 114 /* the down arrow under the list, kept in its middle */
#define LIST_ARROW1 126
#define LIST_ARROW_MOVE 1   /* the list's middle moves this far */
#define LIST_BORDER_COL 100 /* a column of the lower border without the arrow */
#define LIST_ICON_ROWS 16   /* the L and R icons at their own size and place */
#define LIST_ICON_COLS 16
#define LIST_GREY 108     /* the frame and the scroll track ... */
#define LIST_END_GREY 149 /* ... and the track's rounded end: as bright as each other as these, dimmed too */
#define LIST_GREY_NEAR 8  /* (in 149ths of the track's: the Thor draws 107 and 148, the tutorials 109 and 150) */
#define LIST_GREY_MIN 20
#define LIST_EDGE_ROW0 60 /* rows its left edge is looked for at, as well as LIST_SIDE_ROW */
#define LIST_EDGE_ROW1 140
#define LAYER_BG1 (1u << 9) /* compose.h: KDF_BG_ON_SHIFT + 1 */
#define LAYER_OBJ 0x10u     /* KDF_OBJ_ON */
#define LAYER_BG0 (1u << 8) /* KDF_BG_ON_SHIFT + 0, + 2 */
#define LAYER_BG2 (1u << 10)

/* The list's frame and scroll track as both lists draw them (the tutorials' too, told apart by their
 * header: its frame shares its entries' layer, and every tutorial already shows). */
/* The frame's left edge at row y: the pointing hand covers it beside the chosen entry. */
static int list_edge(const uint32_t *ds, int y, uint32_t track)
{
    const uint32_t edge = at(ds, 10, y);
    return at(ds, 9, y) != edge && edge == track;
}

static int tell_missions(const uint32_t *ds)
{
    const uint32_t track = at(ds, 240, 150), end = at(ds, 240, 173);
    return grey(track) && red(track) >= LIST_GREY_MIN && grey(end) &&
           abs(red(end) * LIST_GREY - red(track) * LIST_END_GREY) <= red(track) * LIST_GREY_NEAR &&
           at(ds, LIST_TRACK_FOOT, 175) == track &&
           (list_edge(ds, LIST_EDGE_ROW0, track) || list_edge(ds, LIST_SIDE_ROW, track) ||
            list_edge(ds, LIST_EDGE_ROW1, track)) &&
           !uniform_row(ds, 14);
}

static float list_column(float ox, int seam)
{
    if (ox <= (float)(seam - LIST_SHIFT)) {
        return ox + LIST_SHIFT;
    }
    if (ox <= (float)(seam - LIST_SHIFT + LIST_WIDEN)) {
        return (float)seam + 0.5f;
    }
    return ox + (float)(LIST_SHIFT - LIST_WIDEN);
}

/* Column x the same as the next on the frame's entries and the next one under them, in the extra rows sampled
 * after the screen's: repeating it stretches nothing. */
static int list_plain_column(const uint32_t *ds, int ds_rows, int x)
{
    for (int y = LIST_IN_ROW0; y < ds_rows; ++y) {
        if ((y < LIST_FRAME_BOTTOM || y >= H) && at(ds, x, y) != at(ds, x + 1, y)) {
            return 0;
        }
    }
    return 1;
}

/* Column x among `wanted` plain ones together: widening there splits no name, however long. */
static int list_clear_column(const uint8_t *plain, int x, int wanted)
{
    int run = 1;
    for (int k = x - 1; k >= LIST_SEAM0 && plain[k - LIST_SEAM0]; --k) {
        ++run;
    }
    for (int k = x + 1; k <= LIST_SEAM1 && plain[k - LIST_SEAM0]; ++k) {
        ++run;
    }
    return plain[x - LIST_SEAM0] && run >= wanted;
}

/* The column to repeat. A challenge's list, on any of its pages: the last plain one inside the selected entry's bar,
 * past its marks, for the rows a long name reaches them on (list_row_seams has the others); it is never one before the
 * marks for a page without a long name, so that they stay where they are. Another list: the one in use while
 * it stays clear, so that nothing moves as the list scrolls; else the nearest clear one; else the last gap before its
 * ranks, its crowns as far right as on its other pages; else that last one too. The plain columns after a crown are
 * no choice: widening there leaves the crown where the DS has it, left of the other pages'. */
static int list_seam(const uint32_t *ds, int ds_rows)
{
    static int seam = LIST_SEAM;
    uint8_t plain[LIST_SEAM1 - LIST_SEAM0 + 1];
    int marks = 0;
    for (int x = LIST_SEAM0; x <= LIST_SEAM1; ++x) {
        plain[x - LIST_SEAM0] = (uint8_t)list_plain_column(ds, ds_rows, x);
    }
    for (int x = LIST_MARKS0; x <= LIST_MARKS1; ++x) {
        marks |= !plain[x - LIST_SEAM0];
    }
    if (!marks && seam <= LIST_SEAM_LAST && list_clear_column(plain, seam, LIST_SEAM_RUN)) {
        return seam;
    }
    for (int d = 0; !marks && (LIST_SEAM - d >= LIST_SEAM0 || LIST_SEAM + d <= LIST_SEAM_LAST); ++d) {
        const int r = LIST_SEAM + d, l = LIST_SEAM - d;
        if (r <= LIST_SEAM_LAST && list_clear_column(plain, r, LIST_SEAM_RUN)) {
            return seam = r;
        }
        if (l >= LIST_SEAM0 && list_clear_column(plain, l, LIST_SEAM_RUN)) {
            return seam = l;
        }
    }
    for (int x = LIST_RANK_GAP0; !marks && x <= LIST_RANK_GAP1; ++x) {
        if (plain[x - LIST_SEAM0]) {
            return seam = x;
        }
    }
    for (int x = LIST_SEAM_LAST; !marks && x >= LIST_SEAM0; --x) {
        if (list_clear_column(plain, x, LIST_SEAM_GAP)) {
            return seam = x;
        }
    }
    for (int x = marks ? LIST_BAR_LAST : LIST_SEAM_LAST; x >= LIST_SEAM0; --x) {
        if (plain[x - LIST_SEAM0]) {
            return seam = x;
        }
    }
    return seam;
}

/* A challenge's list, each row of its entries: the marks' rows widened before them, as far right as the DS has them,
 * and any other row but a name's long enough to reach them. Their hash, 0 on another list. */
static uint32_t list_row_seams(const uint32_t *ds, int ds_rows, int16_t *row_seam)
{
    uint32_t hash = 2166136261u;
    uint8_t plain[LIST_SEAM1 - LIST_SEAM0 + 1];
    int marks = 0;
    for (int x = LIST_MARKS0; x <= LIST_MARKS1; ++x) {
        plain[x - LIST_SEAM0] = (uint8_t)list_plain_column(ds, ds_rows, x);
        marks |= !plain[x - LIST_SEAM0];
    }
    if (!marks) {
        return 0u;
    }
    for (int y = LIST_IN_ROW0; y < ds_rows; ++y) {
        int clear = y < LIST_FRAME_BOTTOM || y >= H;
        for (int x = LIST_MARKS_FROM; clear && x < LIST_MARKS_TO; ++x) {
            clear = at(ds, x, y) == at(ds, x + 1, y);
        }
        row_seam[y] = (int16_t)(clear ? LIST_MARKS_SEAM : 0);
        hash = (hash ^ (uint32_t)row_seam[y]) * 16777619u;
    }
    return hash;
}

/* The row of the track its added rows go in at: over its rounded end, or over the thumb when it lies there (the
 * list's last page), which then still ends the track. */
static int list_track_cut(const uint32_t *ds, int foot)
{
    int y = LIST_TRACK_END;
    while (y > LIST_PLAIN0 && at(ds, LIST_THUMB_COL, y - 1) != at(ds, LIST_THUMB_COL, foot)) {
        --y;
    }
    return y;
}

/* The extra rows one colour under the entries, not black: the game draws nothing there (the theater's list keeps its
 * entries in the layers left out, and they show what is behind them). Or the list's last page, the thumb on the
 * track's end: no entry is under it, and what the rows hold is an entry already shown. */
static int list_rows_empty(const uint32_t *ds, int ds_rows, int cut)
{
    const uint32_t c = ds_rows > H ? at(ds, LIST_IN0, H) : 0u;
    if (cut < LIST_TRACK_END) {
        return 1;
    }
    if (c == 0u) {
        return 0;
    }
    for (int y = H; y < ds_rows; ++y) {
        for (int x = LIST_IN0; x < LIST_IN1; ++x) {
            if (at(ds, x, y) != c) {
                return 0;
            }
        }
    }
    return 1;
}

void khdays_lower_list_track_touch(int ds_x, float at, int *ds_y)
{
    if (ds_x >= LIST_TRACK0 && ds_x < LIST_TRACK1) {
        *ds_y = (int)(at * (float)H);
    }
}

static int map_missions(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy)
{
    const float e = p->extra;
    if (oy < LIST_ICON_ROWS && (ox < LIST_ICON_COLS || ox >= KHDAYS_LOWER_DS_W - LIST_ICON_COLS)) {
        *sx = ox;
        *sy = oy;
        return 1;
    }
    {
        /* the row in the sampled pixels: the DS's, then the extra rows' after them */
        const int row = oy < (float)LIST_FRAME_BOTTOM ? (int)oy : H + (int)oy - LIST_FRAME_BOTTOM;
        const int seam = oy < (float)LIST_FRAME_BOTTOM + e && p->row_seam[row] != 0 ? p->row_seam[row] : p->seam;
        *sx = list_column(ox, seam);
    }
    if (oy >= (float)LIST_FRAME_BOTTOM + e) {
        /* the lower border, the down arrow in the widened list's middle */
        *sy = oy - e;
        if (ox >= (float)(LIST_ARROW0 + LIST_ARROW_MOVE) && ox < (float)(LIST_ARROW1 + LIST_ARROW_MOVE)) {
            *sx = ox - LIST_ARROW_MOVE;
        } else if (*sx >= (float)LIST_ARROW0 && *sx < (float)LIST_ARROW1) {
            *sx = (float)LIST_BORDER_COL + 0.5f;
        }
    } else if (*sx >= (float)LIST_TRACK0 && *sx < (float)LIST_TRACK1 && oy >= (float)p->cut) {
        *sy = oy < (float)p->cut + e ? (float)p->foot + 0.5f : oy - e; /* the track's plain row, at its middle */
    } else if (oy < (float)LIST_FRAME_BOTTOM) {
        *sy = oy;
    } else if (*sx >= (float)LIST_IN0 && *sx < (float)LIST_IN1) {
        if (p->empty) {
            return 0;
        }
        *sy = (float)KHDAYS_LOWER_ROWS + oy; /* the next missions, as the game drew them under its frame */
    } else {
        *sy = (float)p->top + 0.5f; /* the frame's sides, a plain row of them at its middle (as it was told plain by) */
    }
    return 1;
}

/* ---------------------------------------------------------------------------------------------------- */

int khdays_lower_screens_tell(const uint32_t *ds, int ds_rows)
{
    (void)ds_rows;
    if (tell_field(ds)) {
        return KHDAYS_LOWER_FIELD;
    }
    if (tell_load(ds)) {
        return KHDAYS_LOWER_LOAD;
    }
    if (tell_summary(ds)) {
        return KHDAYS_LOWER_SUMMARY;
    }
    if (tell_missions(ds)) {
        return KHDAYS_LOWER_MISSIONS;
    }
    if (tell_characters(ds)) {
        return KHDAYS_LOWER_CHARACTERS;
    }
    if (tell_groups(ds)) {
        return KHDAYS_LOWER_GROUPS;
    }
    if (tell_status(ds)) {
        return KHDAYS_LOWER_STATUS;
    }
    if (tell_title(ds)) {
        return KHDAYS_LOWER_TITLE;
    }
    if (tell_shop(ds)) {
        return KHDAYS_LOWER_SHOP;
    }
    if (tell_new_game(ds)) {
        return KHDAYS_LOWER_NEW_GAME;
    }
    return khdays_lower_pages_tell(ds); /* the lists drawn a page at a time, a fade (lower_pages.c) */
}

int khdays_lower_screens_place(int screen, const uint32_t *ds, int ds_rows, float out_h, KhdaysLowerPlace *place,
                               int *key)
{
    static const int status_left[][2] = {{82, 6}, {98, 6}, {114, 6}, {130, 6}, {150, 7}};
    static const int status_right[][2] = {{12, 4}, {28, 4}, {44, 4}, {60, 4}, {76, 4}, {92, 4}, {106, 4}, {124, 3}};
    const int rows = (int)ceilf(out_h);
    memset(place, 0, sizeof(*place));
    place->out_h = out_h;
    place->extra = out_h - (float)H;
    *key = 0;
    if (place->extra <= 0.0f || rows > KHDAYS_LOWER_ROWS_MAX) {
        return 0;
    }
    switch (screen) {
    case KHDAYS_LOWER_FIELD: {
        /* the room's whole map is in BG3 (scrolled to the player; the box is a hole in BG2's panel), so the rows a
         * taller box shows above and below the DS's are BG3 alone at those rows */
        const int band = (int)ceilf(place->extra / 2.0f) + 1;
        place->map = map_field;
        if (MAP_IN1 - MAP_IN0 + 2 * band <= FIELD_ROWS_MAX && MAP_IN0 - band >= 0) {
            place->row0 = MAP_IN0 - band;
            place->row_count = MAP_IN1 - MAP_IN0 + 2 * band;
            place->layers_off = LAYER_BG0 | LAYER_BG1 | LAYER_BG2 | LAYER_OBJ;
            place->rows_optional = 1;
        }
        return 1;
    }
    case KHDAYS_LOWER_LOAD: {
        /* the divider over the help line, its threshold faded as the screen is: a fade keeps c x a + w of a
         * channel c, w the black row under the header's line, a from that line's blue */
        const int w = (int)red(at(ds, 128, 15)), a_blue = (int)blue(at(ds, 128, 14)) - w;
        const int line = divider(ds, 20, 3 * w + 3 * LOAD_DIVIDER * a_blue / LOAD_LINE_BLUE);
        float room;
        place->map = map_zoom;
        place->top = LOAD_TOP;
        place->foot = line > LOAD_TOP ? line - 1 : H;
        room = ((float)(place->foot - place->top) + place->extra) / (float)(place->foot - place->top);
        place->zoom = LOAD_ZOOM < room ? LOAD_ZOOM : room; /* no more than the display has rows for */
        place->cx = LOAD_CX;
        *key = place->foot;
        return 1;
    }
    case KHDAYS_LOWER_CHARACTERS: {
        const int line = characters_line(ds) ? CHARS_LINE : -1;
        const int edge = CHARS_EDGE * sum(at(ds, 0, CHARS_LINE)) / (3 * 255); /* dimmed as the line is */
        int c0 = W, c1 = -1;
        float half, zoom;
        place->map = map_zoom;
        place->split = 1; /* the backdrop around the grid */
        place->top = CHARS_TOP;
        place->foot = line > CHARS_TOP ? line - 1 : H;
        for (int y = place->top; y < place->foot; ++y) {
            for (int x = 0; x < W; ++x) {
                const uint32_t c = at(ds, x, y), b = at(ds, 2, y);
                const int d = (red(c) > red(b) ? red(c) - red(b) : red(b) - red(c)) +
                              (green(c) > green(b) ? green(c) - green(b) : green(b) - green(c)) +
                              (blue(c) > blue(b) ? blue(c) - blue(b) : blue(b) - blue(c));
                if (d > edge) {
                    c0 = x < c0 ? x : c0;
                    c1 = x > c1 ? x : c1;
                }
            }
        }
        place->cx = W / 2.0f;
        half = c1 < 0 ? W / 2.0f
                      : (W / 2.0f - (float)c0 > (float)c1 + 1.0f - W / 2.0f ? W / 2.0f - (float)c0
                                                                            : (float)c1 + 1.0f - W / 2.0f) +
                            CHARS_FREE;
        zoom = (W / 2.0f) / half;
        zoom = zoom < CHARS_ZOOM_MAX ? zoom : CHARS_ZOOM_MAX;
        zoom = zoom < ((float)(place->foot - place->top) + place->extra) / (float)(place->foot - place->top)
                   ? zoom
                   : ((float)(place->foot - place->top) + place->extra) / (float)(place->foot - place->top);
        place->zoom = zoom < 1.0f ? 1.0f : zoom;
        *key = place->foot * 1000 + (int)(place->zoom * 100.0f);
        return 1;
    }
    case KHDAYS_LOWER_TITLE: place->map = map_title; return 1;
    case KHDAYS_LOWER_GROUPS: {
        /* the help and its line at the bottom at their own size; all above them enlarged both ways about the
         * middle by the rows the display adds (the characters' most at most), the backdrop going on if any are left */
        const float room = ((float)CHARS_LINE + place->extra) / (float)CHARS_LINE;
        place->map = map_zoom;
        place->split = ZOOM_BACKDROP_ON;
        place->top = 0;
        place->foot = CHARS_LINE;
        place->cx = W / 2.0f;
        place->zoom = CHARS_ZOOM_MAX < room ? CHARS_ZOOM_MAX : room;
        return 1;
    }
    case KHDAYS_LOWER_NEW_GAME: {
        /* the header at the top and the text box at the bottom at their own size, the panel between enlarged
         * both ways about its middle, the striped backdrop again in the rows that leaves */
        const float room = ((float)(NEW_FOOT - NEW_TOP) + place->extra) / (float)(NEW_FOOT - NEW_TOP);
        place->map = map_zoom;
        place->split = ZOOM_BACKDROP_ON; /* the backdrop around the panel, in step with it */
        place->top = NEW_TOP;
        place->foot = NEW_FOOT;
        place->cx = W / 2.0f;
        place->zoom = NEW_ZOOM_MAX < room ? NEW_ZOOM_MAX : room; /* no more than the display has rows for */
        return 1;
    }
    case KHDAYS_LOWER_SHOP:
        place->map = map_shop;
        place->zoom = ((float)SHOP_FOOT + place->extra) / (float)SHOP_FOOT;
        place->split = shop_icons(ds);
        *key = place->split;
        return 1;
    case KHDAYS_LOWER_STATUS:
        place->map = khdays_lower_map_rows;
        place->split = STATUS_SPLIT;
        khdays_lower_spread(place->rows[0], rows, status_left, (int)(sizeof(status_left) / sizeof(status_left[0])));
        khdays_lower_spread(place->rows[1], rows, status_right, (int)(sizeof(status_right) / sizeof(status_right[0])));
        khdays_lower_plain_copies(place, ds, rows);
        return 1;
    case KHDAYS_LOWER_MISSIONS:
        place->map = map_missions;
        place->row0 = LIST_FRAME_BOTTOM;
        place->row_count = (int)ceilf(place->extra) + 1;
        place->layers_off = LAYER_BG1 | LAYER_OBJ; /* the frame and the sprites: the entries alone */
        place->top = khdays_lower_plain_row(ds, LIST_PLAIN0, LIST_TRACK_END, 0, LIST_IN0);
        place->foot = khdays_lower_plain_row(ds, LIST_PLAIN0, LIST_TRACK_END, LIST_TRACK0, LIST_TRACK1);
        place->seam = list_seam(ds, ds_rows);
        place->cut = list_track_cut(ds, place->foot);
        place->empty = list_rows_empty(ds, ds_rows, place->cut);
        *key = (int)((unsigned)(place->seam - LIST_SEAM0) << 24 | (unsigned)place->top << 16 |
                     (unsigned)place->foot << 8 | (unsigned)place->cut | (place->empty ? 1u << 31 : 0u)) ^
               (int)list_row_seams(ds, ds_rows, place->row_seam);
        return 1;
    case KHDAYS_LOWER_SUMMARY: {
        int n = 0;
        const int blank = summary_blank_row(ds);
        const int track_row = khdays_lower_plain_row(ds, SUM_TRACK_TOP, SUM_TRACK_END, SUM_TRACK, SUM_RIGHT);
        place->map = map_summary;
        place->split = tab_icons(ds); /* Mission Mode's L and R icons, kept at their own size */
        *key = place->split + blank * 10 + track_row * 10000;
        place->zoom = (float)W / (float)(SUM_RIGHT - SUM_LEFT);
        if ((float)(SUM_FOOT + SUM_LINE1 - SUM_LINE0) * place->zoom > out_h - (float)(H - SUM_FOOT)) {
            return 0; /* a display too short for the added line */
        }
        int t = 0;
        for (int y = 0; y < SUM_FOOT; ++y) {
            if (y == SUM_LINE1) {
                for (int k = SUM_LINE0; k < SUM_LINE1; ++k) {
                    place->rows[0][n++] = (int16_t)(k == SUM_RULE ? SUM_RULE : blank);
                }
            }
            if (y == SUM_TRACK_END) {
                for (int k = SUM_LINE0; k < SUM_LINE1; ++k) {
                    place->rows[1][t++] = (int16_t)track_row; /* the track's added rows, above its end */
                }
            }
            place->rows[0][n++] = (int16_t)y;
            place->rows[1][t++] = (int16_t)y;
        }
        return 1;
    }
    default: return khdays_lower_pages_place(screen, ds, rows, place, key);
    }
}
