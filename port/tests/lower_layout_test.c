/* khdays-lower-layout-test: the lower screen laid out as tall as the Thor's lower display
 * (host/screens/lower_layout.h), on synthetic screens: each told by its pixels, the DS's shape for one
 * it does not know, the pieces where the designs put them (docs/LOWER_DISPLAY.md), the characters'
 * zoom measured from their grid, and a touch going back to the DS pixel it shows. */
#include "../host/screens/lower_held.h"
#include "../host/screens/lower_layout.h"
#include "../host/screens/lower_pixels.h"
#include "../host/screens/lower_screens.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);                                      \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

#define DS_W 256
#define DS_H 192
#define SCALE 4              /* the picture: the DS's screen at 4x */
#define OUT_W (DS_W * SCALE) /* the display: as wide, 31 DS rows taller (the Thor's 1240 x 1080 in shape) */
#define OUT_H 892

static uint8_t picture[DS_H * SCALE][DS_W * SCALE][4];
static uint8_t out[OUT_H][OUT_W][4];
static uint32_t ds[DS_W * (DS_H + KHDAYS_LOWER_OVERSCAN)];

/* A DS pixel of the picture (all its SCALE x SCALE). */
static void put(int x, int y, uint32_t rgb)
{
    for (int dy = 0; dy < SCALE; ++dy) {
        for (int dx = 0; dx < SCALE; ++dx) {
            uint8_t *p = picture[y * SCALE + dy][x * SCALE + dx];
            p[0] = (uint8_t)(rgb >> 16);
            p[1] = (uint8_t)(rgb >> 8);
            p[2] = (uint8_t)rgb;
            p[3] = 255;
        }
    }
}
static void rect(int x0, int y0, int x1, int y1, uint32_t rgb)
{
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            put(x, y, rgb);
        }
    }
}
/* Each DS pixel its own colour, so where one lands tells where it came from. */
static void numbered(void)
{
    for (int y = 0; y < DS_H; ++y) {
        for (int x = 0; x < DS_W; ++x) {
            put(x, y, 0x010000u * (uint32_t)(y & 127) | 0x000100u * (uint32_t)(x & 127) | 0x7fu);
        }
    }
}

static const KhdaysLowerPicture pic = {&picture[0][0][0], DS_W *SCALE, DS_H *SCALE, DS_W *SCALE * 4, NULL, 0, 0, 0};

/* Lays the picture out; the screen told. */
static int lay(KhdaysLowerLayout *l)
{
    int rows, screen;
    khdays_lower_sample(&pic, ds, &rows);
    screen = khdays_lower_screen(ds, rows);
    CHECK(khdays_lower_layout(l, &pic, ds, rows, screen, OUT_W, OUT_H));
    khdays_lower_draw(l, &pic, &out[0][0][0], OUT_W * 4);
    return screen;
}

/* The DS pixel the display's middle of DS dot (ox, oy) shows: through the touch's way back. */
static int shows(const KhdaysLowerLayout *l, float ox, float oy, int *x, int *y)
{
    return khdays_lower_touch(l, (int)(ox * SCALE), (int)(oy * SCALE), x, y);
}

static void test_unknown(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    numbered();
    CHECK(lay(&l) == KHDAYS_LOWER_NONE);
    /* centred: about 15.5 DS rows of black above and below */
    CHECK(out[10][100][0] == 0 && out[10][100][3] == 255);
    CHECK(!shows(&l, 100, 5, &x, &y));
    CHECK(shows(&l, 100.5f, 100.5f, &x, &y) && x == 100 && (y == 84 || y == 85));
    khdays_lower_free(&l);
}

/* The picture faded `white` / 255 of the way to white. */
static void whiten(int white)
{
    for (int yy = 0; yy < DS_H; ++yy) {
        for (int xx = 0; xx < DS_W; ++xx) {
            uint8_t *p = picture[yy * SCALE][xx * SCALE];
            uint32_t c = 0;
            for (int k = 0; k < 3; ++k) {
                c = c << 8 | (uint32_t)(p[k] + (255 - p[k]) * white / 255);
            }
            put(xx, yy, c);
        }
    }
}

/* The picture dimmed to `keep` / 255, as under a dialog. */
static void dim(int keep)
{
    for (int yy = 0; yy < DS_H; ++yy) {
        for (int xx = 0; xx < DS_W; ++xx) {
            uint8_t *p = picture[yy * SCALE][xx * SCALE];
            put(xx, yy,
                (uint32_t)(p[0] * keep / 255) << 16 | (uint32_t)(p[1] * keep / 255) << 8 |
                    (uint32_t)(p[2] * keep / 255));
        }
    }
}

static void field(void)
{
    numbered();
    rect(0, 0, DS_W, 23, 0x000000u);
    rect(0, 23, DS_W, 24, 0xffffffu);  /* the line under the objective */
    rect(24, 28, 232, 148, 0xffffffu); /* the panel */
    rect(32, 64, 97, 140, 0x000000u);  /* the target's box */
}

static void test_field(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    field();
    CHECK(lay(&l) == KHDAYS_LOWER_FIELD);
    CHECK(shows(&l, 50.5f, 10.5f, &x, &y) && x == 50 && y == 10);                 /* the header stays */
    CHECK(shows(&l, 50.5f, 222.5f, &x, &y) && x == 50 && (y == 191 || y == 190)); /* the bar at the bottom */
    CHECK(shows(&l, 60.5f, 140.5f, &x, &y) && y >= 67 && y < 137);                /* inside the grown target box */
    CHECK(shows(&l, 10.5f, 170.5f, &x, &y) && y < 148);                           /* the pattern beside it, again */
    khdays_lower_free(&l);
    /* the pause dims it: still the field */
    field();
    for (int yy = 0; yy < DS_H; ++yy) {
        for (int xx = 0; xx < DS_W; ++xx) {
            uint8_t *p = picture[yy * SCALE][xx * SCALE];
            put(xx, yy,
                (uint32_t)(p[0] * 134 / 255) << 16 | (uint32_t)(p[1] * 134 / 255) << 8 | (uint32_t)(p[2] * 134 / 255));
        }
    }
    CHECK(lay(&l) == KHDAYS_LOWER_FIELD);
    khdays_lower_free(&l);
    /* a mission starting: the panel there, the header still sliding in */
    field();
    rect(0, 0, DS_W, 28, 0x212121u);
    rect(24, 30, 232, 31, 0x938c93u); /* the panel's lilac top edge */
    CHECK(lay(&l) == KHDAYS_LOWER_FIELD);
    dim(97); /* fading in from black */
    CHECK(lay(&l) == KHDAYS_LOWER_FIELD);
    /* no header, dimmed as the game dims it: the edge's tint gone */
    field();
    rect(0, 0, DS_W, 28, 0x141414u);
    rect(24, 28, 232, 148, 0x868686u);
    rect(32, 64, 97, 140, 0x000000u);
    rect(24, 30, 232, 31, 0x4d4d4du);
    CHECK(lay(&l) == KHDAYS_LOWER_FIELD);
    /* a grey line as bright as the white is no such edge */
    rect(24, 30, 232, 31, 0x868686u);
    CHECK(lay(&l) != KHDAYS_LOWER_FIELD);
    khdays_lower_free(&l);
}

/* The map box's rows past the DS's: the room's map from the extra rows the layout asks for (the map's layer alone),
 * at their own DS rows; until those come, the field still laid out, the box's edge rows there. */
static uint8_t field_rows[128 * SCALE][DS_W * SCALE][4];

static void test_field_map_rows(void)
{
    KhdaysLowerLayout l = {0};
    KhdaysLowerPicture with = pic;
    int x, y, rows, screen;
    field();
    CHECK(lay(&l) == KHDAYS_LOWER_FIELD); /* no rows yet: laid out all the same */
    CHECK(l.want_rows > 0 && l.want_row0 < 56 && l.want_row0 + l.want_rows > 136 && l.want_rows <= 128);
    CHECK(shows(&l, 160.5f, 60.5f, &x, &y) && y == 56);   /* above the box: its top row, for now */
    CHECK(shows(&l, 160.5f, 160.5f, &x, &y) && y == 135); /* below it: its bottom row */
    for (int r = 0; r < l.want_rows * SCALE; ++r) {
        for (int c = 0; c < DS_W * SCALE; ++c) {
            field_rows[r][c][0] = 0x12; /* the map's layer alone: one colour, to be told apart */
            field_rows[r][c][1] = 0x34;
            field_rows[r][c][2] = (uint8_t)(r / SCALE); /* ... and its row */
            field_rows[r][c][3] = 255;
        }
    }
    with.overscan = &field_rows[0][0][0];
    with.overscan_rows = l.want_rows * SCALE;
    with.overscan_pitch = DS_W * SCALE * 4;
    with.overscan_row0 = l.want_row0;
    khdays_lower_sample(&with, ds, &rows);
    screen = khdays_lower_screen(ds, rows);
    CHECK(screen == KHDAYS_LOWER_FIELD);
    CHECK(khdays_lower_layout(&l, &with, ds, rows, screen, OUT_W, OUT_H));
    khdays_lower_draw(&l, &with, &out[0][0][0], OUT_W * 4);
    /* about 15.5 rows above the box: the map's own rows over it (DS row 45 there), then the box's rows as they were */
    CHECK(out[60 * SCALE + 2][160 * SCALE + 2][0] == 0x12 && out[60 * SCALE + 2][160 * SCALE + 2][1] == 0x34 &&
          out[60 * SCALE + 2][160 * SCALE + 2][2] == 45 - l.want_row0);
    CHECK(shows(&l, 160.5f, 100.5f, &x, &y) && (y == 84 || y == 85));
    CHECK(out[160 * SCALE + 2][160 * SCALE + 2][0] == 0x12 &&
          out[160 * SCALE + 2][160 * SCALE + 2][2] == 145 - l.want_row0);
    CHECK(shows(&l, 60.5f, 140.5f, &x, &y) && y >= 67 && y < 137); /* the target's box as before */
    {
        /* a frame the field is not told on (a notice over it): its rows still asked for a while, then not */
        const int row0 = l.want_row0, want = l.want_rows;
        numbered();
        CHECK(lay(&l) == KHDAYS_LOWER_NONE && l.want_row0 == row0 && l.want_rows == want);
        for (int i = 0; i < 40; ++i) {
            lay(&l);
        }
        CHECK(l.want_rows == 0);
    }
    khdays_lower_free(&l);
}

static void test_load(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    numbered();
    rect(0, 14, DS_W, 15, 0x142167u); /* the header's blue line */
    rect(0, 15, DS_W, 16, 0x000000u);
    rect(0, 144, DS_W, 146, 0x424242u); /* the divider over the help line */
    CHECK(lay(&l) == KHDAYS_LOWER_LOAD);
    CHECK(shows(&l, 30.5f, 5.5f, &x, &y) && x == 30 && y == 5);                       /* the header stays */
    CHECK(shows(&l, 30.5f, 200.5f, &x, &y) && x == 30 && y == 169);                   /* the help line at the bottom */
    CHECK(shows(&l, 128.0f, 95.0f, &x, &y) && abs(x - 130) <= 1 && abs(y - 79) <= 1); /* the list's middle */
    CHECK(shows(&l, 30.0f, 95.0f, &x, &y) && x > 30);                                 /* the list enlarged about it */
    {
        /* through a fade the divider is found as before: the same layout */
        const int key = l.key;
        for (int keep = 240; keep >= 60; keep -= 30) {
            numbered();
            rect(0, 14, DS_W, 15, 0x142167u);
            rect(0, 15, DS_W, 16, 0x000000u);
            rect(0, 20, DS_W, 21, 0x212121u); /* a plain row of the list's backdrop */
            rect(0, 144, DS_W, 146, 0x424242u);
            dim(keep);
            CHECK(lay(&l) == KHDAYS_LOWER_LOAD && l.key == key);
        }
        for (int white = 30; white <= 210; white += 30) {
            /* and through a fade to white */
            numbered();
            rect(0, 14, DS_W, 15, 0x142167u);
            rect(0, 15, DS_W, 16, 0x000000u);
            rect(0, 20, DS_W, 21, 0x000000u);
            rect(0, 144, DS_W, 146, 0x424242u);
            whiten(white);
            CHECK(lay(&l) == KHDAYS_LOWER_LOAD && l.key == key);
        }
    }
    khdays_lower_free(&l);
}

/* A display only a little taller than the DS's: Load enlarged no more than it has rows for. */
static void test_load_short(void)
{
    KhdaysLowerPlace place;
    int key, rows;
    numbered();
    rect(0, 14, DS_W, 15, 0x142167u);
    rect(0, 15, DS_W, 16, 0x000000u);
    rect(0, 144, DS_W, 146, 0x424242u);
    khdays_lower_sample(&pic, ds, &rows);
    CHECK(khdays_lower_screens_place(KHDAYS_LOWER_LOAD, ds, DS_H, (float)DS_H + 4.0f, &place, &key));
    CHECK(place.zoom <= ((float)(place.foot - place.top) + 4.0f) / (float)(place.foot - place.top) + 0.0001f);
}

static void characters(int grid_x0, int grid_x1)
{
    rect(0, 0, DS_W, DS_H, 0x242424u);
    rect(40, 20, 140, 21, 0x000000u);           /* the black band under the title */
    rect(grid_x0, 32, grid_x1, 160, 0xd0d0d0u); /* the portraits */
    rect(0, 176, DS_W, 177, 0xffffffu);         /* the line over the help */
    rect(0, 177, DS_W, DS_H, 0x000000u);
}

static void test_characters(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    /* the base roster: room for the most zoom */
    characters(44, 212);
    CHECK(lay(&l) == KHDAYS_LOWER_CHARACTERS);
    CHECK(shows(&l, 128.0f, 30.0f, &x, &y) && y < 32);               /* above the grid */
    CHECK(fabsf((float)l.key - (175.0f * 1000.0f + 120.0f)) < 1.5f); /* zoom 1.2 */
    /* every character: the zoom keeps 4 DS columns free each side */
    characters(8, 248);
    CHECK(lay(&l) == KHDAYS_LOWER_CHARACTERS);
    CHECK(l.key % 1000 < 104 && l.key % 1000 >= 100);
    {
        /* through a fade to black: still the characters, laid out alike */
        const int key = l.key;
        for (int keep = 230; keep >= 80; keep -= 30) {
            characters(8, 248);
            dim(keep);
            CHECK(lay(&l) == KHDAYS_LOWER_CHARACTERS && l.key == key);
        }
    }
    CHECK(shows(&l, 1.5f, 100.0f, &x, &y) && x < 8); /* the backdrop beside the grid */
    CHECK(shows(&l, 254.5f, 100.0f, &x, &y) && x >= 248);
    khdays_lower_free(&l);
    /* the multiplayer groups' page: the same line and dark top, no title band: not the characters */
    characters(60, 200);
    rect(40, 20, 140, 21, 0x212121u);
    CHECK(lay(&l) != KHDAYS_LOWER_CHARACTERS);
    khdays_lower_free(&l);
}

/* Multiplayer's groups: the help and its line at their own size at the bottom, all above enlarged about the
 * middle; dimmed, still the page. */
static void test_groups(void)
{
    KhdaysLowerLayout l = {0};
    const float extra = (float)(OUT_H - DS_H * SCALE) / SCALE;
    int x, y;
    for (int r = 0; r < 176; ++r) {
        rect(0, r, DS_W, r + 1, r % 4 < 2 ? 0x242424u : 0x2c2c2cu); /* the backdrop's stripes */
    }
    rect(42, 20, 213, 133, 0x505050u);  /* the list's box: its inside ... */
    rect(42, 20, 43, 131, 0xa0a0a0u);   /* ... its light left edge ... */
    rect(213, 22, 215, 133, 0x000000u); /* ... and its shadow, beside it and under it */
    rect(44, 133, 215, 134, 0x000000u);
    rect(0, 176, DS_W, 177, 0xffffffu); /* the line over the help */
    rect(0, 177, DS_W, DS_H, 0x000000u);
    rect(8, 181, 60, 188, 0xd0d0d0u); /* OK, Back */
    CHECK(lay(&l) == KHDAYS_LOWER_GROUPS);
    CHECK(shows(&l, 30.5f, 184.5f + extra, &x, &y) && x == 30 && y == 184);        /* the help at its size */
    CHECK(shows(&l, 128.5f, 0.5f, &x, &y) && x == 128 && y == 0);                  /* the top row at the top */
    CHECK(shows(&l, 128.5f, 175.5f + extra, &x, &y) && x == 128 && y == 175);      /* the last row over the line */
    CHECK(shows(&l, 30.5f, 100.5f, &x, &y) && x == 45 && y == 85);                 /* enlarged about the middle */
    dim(100);
    CHECK(lay(&l) == KHDAYS_LOWER_GROUPS);
    /* the same backdrop and line without the list's box (another page): not the groups */
    rect(30, 14, 226, 140, 0x242424u);
    CHECK(lay(&l) != KHDAYS_LOWER_GROUPS);
    khdays_lower_free(&l);
}

static void test_status(void)
{
    KhdaysLowerLayout l = {0};
    int x, y, lv = 0, stat = 0;
    numbered();
    rect(0, 0, 72, DS_H, 0x6d141cu);    /* the red panel */
    rect(72, 0, DS_W, DS_H, 0x242424u); /* the stats */
    put(100, 120, 0x000000u);
    CHECK(lay(&l) == KHDAYS_LOWER_STATUS);
    /* each panel's rows spread: the last rows of both at the bottom, the first at the top */
    CHECK(shows(&l, 30.5f, 0.5f, &x, &y) && y == 0);
    CHECK(shows(&l, 30.5f, 222.5f, &x, &y) && y == 191);
    CHECK(shows(&l, 150.5f, 222.5f, &x, &y) && y == 191);
    for (int oy = 0; oy < 223; ++oy) {
        lv += shows(&l, 30.5f, (float)oy + 0.5f, &x, &y) && y == 82;    /* LV's row, repeated */
        stat += shows(&l, 150.5f, (float)oy + 0.5f, &x, &y) && y == 28; /* a stat's */
    }
    CHECK(lv == 7 && stat == 5);
    khdays_lower_free(&l);
}

static void summary(int icons)
{
    numbered();
    rect(0, 0, DS_W, 56, 0x212121u);
    rect(8, 8, 248, 40, 0x62191bu);  /* the card */
    rect(8, 40, 128, 56, 0xb63337u); /* the Summary tab, chosen */
    rect(128, 40, 248, 56, 0x424242u);
    if (icons) {
        rect(2, 2, 14, 12, 0x429230u);    /* L */
        rect(241, 2, 253, 12, 0x429230u); /* R */
    }
    rect(8, 56, 248, 168, 0xffffffu); /* the page */
    rect(0, 168, DS_W, 176, 0x242424u);
    rect(0, 176, DS_W, 177, 0xffffffu);
    rect(0, 177, DS_W, DS_H, 0x000000u);
}

static void test_summary(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    summary(1);
    CHECK(lay(&l) == KHDAYS_LOWER_SUMMARY);
    CHECK(shows(&l, 4.5f, 6.5f, &x, &y) && x == 4 && y == 6);          /* L at its own place and size */
    CHECK(shows(&l, 0.5f, 100.0f, &x, &y) && x == 8);                  /* the page from the edge */
    CHECK(shows(&l, 30.5f, 222.5f, &x, &y) && (y == 191 || y == 190)); /* Embark / Back at the bottom */
    {
        /* the added line is blank: no row of the last line's text (146-158) shows twice */
        int seen[DS_H] = {0};
        for (int oy = 0; oy < 223; ++oy) {
            if (shows(&l, 100.5f, (float)oy + 0.5f, &x, &y)) {
                ++seen[y];
            }
        }
        for (int k = 146; k < 159; ++k) {
            CHECK(seen[k] <= 2); /* the 1.067 zoom shows a row at most twice */
        }
        CHECK(seen[144] > 10);
    }
    khdays_lower_free(&l);
    /* text scrolled on to the row the added line comes from: the line from a blank row, no barcode */
    summary(1);
    for (int c = 24; c < 200; c += 2) {
        put(c, 144, 0x2040e0u);
    }
    CHECK(lay(&l) == KHDAYS_LOWER_SUMMARY);
    {
        int seen[DS_H] = {0};
        for (int oy = 0; oy < 223; ++oy) {
            if (shows(&l, 100.5f, (float)oy + 0.5f, &x, &y)) {
                ++seen[y];
            }
        }
        CHECK(seen[144] <= 2);
        CHECK(seen[145] > 10);
    }
    /* the page's text scrolling by (dark and red letters across the middle): still the summary */
    summary(1);
    rect(24, 96, 232, 124, 0x3a3a3au);
    rect(24, 100, 232, 104, 0xea3729u);
    CHECK(lay(&l) == KHDAYS_LOWER_SUMMARY);
    khdays_lower_free(&l);
    /* the Embark dialog dims it, icons and all: still the summary */
    summary(1);
    dim(128);
    CHECK(lay(&l) == KHDAYS_LOWER_SUMMARY);
    khdays_lower_free(&l);
    /* the story's: no L and R icons, the corners enlarged with the rest */
    summary(0);
    CHECK(lay(&l) == KHDAYS_LOWER_SUMMARY);
    CHECK(shows(&l, 4.5f, 6.5f, &x, &y) && x == 8 + (int)(4.5f * 240.0f / 256.0f));
    summary(0);
    dim(128);
    CHECK(lay(&l) == KHDAYS_LOWER_SUMMARY);
    /* another tab chosen: the Summary tab grey */
    summary(1);
    rect(8, 40, 128, 56, 0x424242u);
    CHECK(lay(&l) == KHDAYS_LOWER_SUMMARY);
    khdays_lower_free(&l);
}

/* A list of missions as the Thor draws it: its greys 107 and 148 (the tutorials' 109 and 150). */
static void test_missions(void)
{
    KhdaysLowerLayout l = {0};
    numbered();
    rect(0, 14, DS_W, 15, 0x212121u);
    put(100, 14, 0x4a4a4au);          /* no header bar across */
    rect(10, 20, 11, 180, 0x6b6b6bu); /* the frame's edge */
    rect(9, 20, 10, 180, 0x4a4a4au);
    rect(232, 20, 248, 176, 0x6b6b6bu);  /* the scroll track */
    rect(236, 172, 244, 175, 0x949494u); /* its rounded end */
    put(232, 175, 0x6b6b6bu);
    CHECK(lay(&l) == KHDAYS_LOWER_MISSIONS);
    CHECK(l.screen == KHDAYS_LOWER_NONE && l.want_rows > 0); /* the DS's shape until its extra rows come */
    rect(0, 96, 16, 104, 0xffffffu); /* the pointing hand beside the chosen entry, over the frame's edge */
    CHECK(lay(&l) == KHDAYS_LOWER_MISSIONS);
    khdays_lower_free(&l);
}

/* The list grown with its extra rows: the frame's sides and the scroll track below the DS's rows take a
 * plain row of theirs, not the hand's beside the chosen entry nor the track's thumb. */
static uint8_t overscan[32 * SCALE][DS_W * SCALE][4];

static void test_missions_grown(void)
{
    KhdaysLowerLayout l = {0};
    KhdaysLowerPicture grown = pic;
    int rows, x, y;
    numbered();
    rect(0, 14, DS_W, 15, 0x212121u);
    put(100, 14, 0x4a4a4au);
    rect(0, 20, 16, 180, 0x303030u);  /* the frame's left side, plain */
    rect(10, 20, 11, 180, 0x6b6b6bu); /* its edge */
    rect(9, 20, 10, 180, 0x4a4a4au);
    rect(222, 20, 248, 176, 0x6b6b6bu); /* the scroll track */
    rect(236, 172, 244, 175, 0x949494u);
    put(232, 175, 0x6b6b6bu);
    rect(0, 96, 16, 104, 0xffffffu);    /* the hand */
    rect(224, 90, 242, 112, 0xc0c0c0u); /* the thumb */
    grown.overscan = &overscan[0][0][0];
    grown.overscan_rows = 32 * SCALE;
    grown.overscan_pitch = DS_W * SCALE * 4;
    grown.overscan_row0 = 176;
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_screen(ds, rows) == KHDAYS_LOWER_MISSIONS);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(l.screen == KHDAYS_LOWER_MISSIONS);
    CHECK(shows(&l, 2.5f, 200.5f, &x, &y) && (y < 96 || y >= 104));   /* the side under the frame */
    CHECK(shows(&l, 246.5f, 180.5f, &x, &y) && (y < 90 || y >= 112)); /* the track's added rows */
    khdays_lower_free(&l);
}

/* The list widened at a column plain on all its rows: a challenge's marks beside its name are not stretched. */
static void test_missions_seam(void)
{
    KhdaysLowerLayout l = {0};
    KhdaysLowerPicture grown = pic;
    int rows, x, y;
    numbered();
    rect(0, 14, DS_W, 15, 0x212121u);
    put(100, 14, 0x4a4a4au);
    rect(10, 20, 11, 180, 0x6b6b6bu);
    rect(9, 20, 10, 180, 0x4a4a4au);
    rect(16, 12, 222, 176, 0x101010u);  /* the entries' plain rows */
    rect(222, 20, 248, 176, 0x6b6b6bu); /* the scroll track */
    rect(236, 172, 244, 175, 0x949494u);
    put(232, 175, 0x6b6b6bu);
    for (int c = 170; c < 200; c += 2) {
        put(c, 30, 0xffffffu); /* a name running on to the marks */
    }
    memset(overscan, 0, sizeof(overscan));
    grown.overscan = &overscan[0][0][0];
    grown.overscan_rows = 32 * SCALE;
    grown.overscan_pitch = DS_W * SCALE * 4;
    grown.overscan_row0 = 176;
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 165.5f, 100.5f, &x, &y) && x == 168); /* the nearest to 178 they leave plain */
    khdays_lower_free(&l);
    for (int line = 4 * SCALE; line < 6 * SCALE; ++line) {
        for (int c = 168 * SCALE; c < 169 * SCALE; ++c) {
            memset(overscan[line][c], 0xff, 4); /* the next entry's words, on that column */
        }
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(rows == DS_H + 32);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 160.5f, 100.5f, &x, &y) && x == 166); /* the nearest plain on them too */
    /* a touch low on the longer scroll track: low on the game's, not the plain row shown there */
    CHECK(khdays_lower_touch(&l, 240 * SCALE, 190 * SCALE, &x, &y) && x >= 222 && y > 150);
    /* a touch on the next entry: past the DS's rows */
    CHECK(khdays_lower_touch(&l, 60 * SCALE, 190 * SCALE, &x, &y) && y >= DS_H);
    khdays_lower_free(&l);
    /* a long name with only a gap between letters near 178: the column is past its end, the name whole */
    memset(overscan, 0, sizeof(overscan));
    numbered();
    rect(10, 20, 11, 180, 0x6b6b6bu);
    rect(9, 20, 10, 180, 0x4a4a4au);
    rect(16, 12, 222, 176, 0x101010u);
    rect(222, 20, 248, 176, 0x6b6b6bu);
    rect(236, 172, 244, 175, 0x949494u);
    put(232, 175, 0x6b6b6bu);
    for (int c = 150; c < 190; c += 2) {
        if (c != 178) {
            put(c, 30, 0xffffffu);
        }
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 181.5f, 100.5f, &x, &y) && x == 189);
    khdays_lower_free(&l);
    /* no room between names and marks (a challenge's): past them, inside the bar */
    for (int c = 150; c < 216; c += 2) {
        put(c, 30, 0xffffffu);
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 210.5f, 30.5f, &x, &y) && x == 217);
    khdays_lower_free(&l);
}

/* The DS row the display's dot (ox, oy) shows, -1 none. */
static int map_row(const KhdaysLowerLayout *l, float ox, float oy)
{
    const int32_t v = l->map[(size_t)(oy * SCALE) * (size_t)l->width + (size_t)(ox * SCALE)];
    return v < 0 ? -1 : (v >> 12) / SCALE;
}

/* A list as the game draws it, for the pages below: entries plain, the frame and the track. */
static void list_frame(void)
{
    memset(overscan, 0, sizeof(overscan));
    numbered();
    rect(0, 14, DS_W, 15, 0x212121u);
    put(100, 14, 0x4a4a4au);
    rect(10, 20, 11, 180, 0x6b6b6bu);
    rect(9, 20, 10, 180, 0x4a4a4au);
    rect(16, 12, 222, 176, 0x101010u);
    rect(222, 20, 248, 176, 0x6b6b6bu);
    rect(236, 172, 244, 175, 0x949494u);
}

/* A challenge's list keeps its column on a page with no long names; the last page, the thumb on the track's end, is
 * still the list, the thumb ending the longer track; a list whose extra rows are one colour shows black there. */
static void test_missions_pages(void)
{
    KhdaysLowerLayout l = {0};
    KhdaysLowerPicture grown = pic;
    int rows, x, y;
    grown.overscan = &overscan[0][0][0];
    grown.overscan_rows = 32 * SCALE;
    grown.overscan_pitch = DS_W * SCALE * 4;
    grown.overscan_row0 = 176;
    /* the marks, and only short names */
    list_frame();
    for (int c = 186; c < 216; c += 3) {
        put(c, 30, 0xffffffu);
    }
    put(60, 40, 0xffffffu);
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 200.5f, 30.5f, &x, &y) && x == 189); /* the marks widened before, as far right as the DS's */
    khdays_lower_free(&l);
    /* a name running up to them on its own row: it stays whole, the marks' row as before */
    for (int c = 150; c < 184; c += 2) {
        put(c, 22, 0xffffffu);
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 174.5f, 22.5f, &x, &y) && x == 183); /* the name's row: not widened there */
    CHECK(shows(&l, 200.5f, 30.5f, &x, &y) && x == 189);
    khdays_lower_free(&l);
    /* a crown's: stops short of those columns, widened before it */
    list_frame();
    for (int c = 193; c < 207; c += 3) {
        put(c, 30, 0xffffffu);
    }
    put(214, 30, 0xffffffu); /* the bar's end */
    put(218, 30, 0xffffffu);
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 215.5f, 100.5f, &x, &y) && x == 204);
    khdays_lower_free(&l);
    /* a page with ranks after long names, only a short gap between them: the crowns stay where they are */
    list_frame();
    for (int c = 150; c < 169; c += 2) {
        put(c, 40, 0xffffffu);
    }
    for (int c = 175; c < 207; c += 2) {
        put(c, 30, 0xffffffu);
    }
    put(214, 30, 0xffffffu);
    put(218, 30, 0xffffffu);
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 215.5f, 100.5f, &x, &y) && x == 204);
    khdays_lower_free(&l);
    /* ranks over the crowns, a name two columns before them, the only 8 plain ones past the crowns: the crowns stay */
    list_frame();
    for (int c = 150; c < 173; c += 2) {
        put(c, 40, 0xffffffu);
    }
    put(175, 30, 0xffffffu); /* its first letter's thick stroke: two columns the same */
    for (int c = 176; c < 207; c += 2) {
        put(c, 30, 0xffffffu);
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 215.5f, 100.5f, &x, &y) && x == 204);
    CHECK(shows(&l, 186.5f, 30.5f, &x, &y) && x == 175); /* the rank whole, the name too */
    CHECK(shows(&l, 187.5f, 30.5f, &x, &y) && x == 176);
    CHECK(shows(&l, 163.5f, 40.5f, &x, &y) && x == 172);
    khdays_lower_free(&l);
    /* a challenge's list before it leaves no column past the crowns behind */
    list_frame();
    for (int c = 186; c < 216; c += 3) {
        put(c, 30, 0xffffffu);
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    khdays_lower_free(&l);
    list_frame();
    for (int c = 193; c < 207; c += 3) {
        put(c, 30, 0xffffffu);
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(shows(&l, 215.5f, 100.5f, &x, &y) && x == 204);
    khdays_lower_free(&l);
    /* the last page: nothing under its entries, whatever the rows hold */
    list_frame();
    rect(224, 130, 238, 176, 0xa6a6a6u);
    for (int line = 0; line < 32 * SCALE; ++line) {
        for (int c = 60 * SCALE; c < 100 * SCALE; ++c) {
            overscan[line][c][1] = 0xff;
            overscan[line][c][3] = 0xff;
        }
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_screen(ds, rows) == KHDAYS_LOWER_MISSIONS);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(l.screen == KHDAYS_LOWER_MISSIONS);
    /* under the thumb's place the track's plain row; the thumb's last row at the bottom of the longer track */
    CHECK(map_row(&l, 243.5f, 129.5f) == 129);
    CHECK(map_row(&l, 243.5f, 135.5f) == 20);
    CHECK(map_row(&l, 243.5f, 174.5f + (float)OUT_H / SCALE - DS_H) == 174);
    CHECK(!shows(&l, 100.5f, 190.5f, &x, &y));
    CHECK(!khdays_lower_touch(&l, 100 * SCALE, 190 * SCALE, &x, &y));
    khdays_lower_free(&l);
    memset(overscan, 0, sizeof(overscan));
    /* the theater's: the entries in the layers left out, the extra rows one colour */
    list_frame();
    for (int line = 0; line < 32 * SCALE; ++line) {
        for (int c = 0; c < DS_W * SCALE; ++c) {
            overscan[line][c][2] = 0xff;
            overscan[line][c][3] = 0xff;
        }
    }
    khdays_lower_sample(&grown, ds, &rows);
    CHECK(khdays_lower_layout(&l, &grown, ds, rows, KHDAYS_LOWER_MISSIONS, OUT_W, OUT_H));
    CHECK(!shows(&l, 100.5f, 190.5f, &x, &y));
    CHECK(!khdays_lower_touch(&l, 100 * SCALE, 190 * SCALE, &x, &y));
    khdays_lower_free(&l);
    memset(overscan, 0, sizeof(overscan));
}

/* How many of the display's rows show DS row `row` at column x. */
static int shown(const KhdaysLowerLayout *l, float x, int row)
{
    int n = 0, sx, sy;
    for (int oy = 0; oy < 223; ++oy) {
        n += shows(l, x, (float)oy + 0.5f, &sx, &sy) && sy == row;
    }
    return n;
}

#define BOARD_FRAME 0x525259u
#define HELD_LABEL 0xe0e040u
#define HELD_PANEL 0x40c0e0u
static uint8_t before[OUT_H][OUT_W][4];

/* The display rows of DS column x showing `rgb`: how many, the first and the last. */
static int column_rows(int x, uint32_t rgb, int *first, int *last)
{
    int n = 0;
    *first = *last = -1;
    for (int oy = 0; oy < OUT_H; ++oy) {
        const uint8_t *p = out[oy][x * SCALE + 1];
        if (((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]) == rgb) {
            *first = *first < 0 ? oy : *first;
            *last = oy;
            ++n;
        }
    }
    return n;
}

/* Whether DS column x shows as it did in `before`. */
static int column_kept(int x)
{
    for (int oy = 0; oy < OUT_H; ++oy) {
        if (memcmp(out[oy][x * SCALE + 1], before[oy][x * SCALE + 1], 4) != 0) {
            return 0;
        }
    }
    return 1;
}

/* The first display row showing DS row `row` in DS column x. */
static int display_row(const KhdaysLowerLayout *l, int x, int row)
{
    int sx, sy;
    for (int oy = 0; oy < OUT_H; ++oy) {
        if (khdays_lower_touch(l, x * SCALE + 1, oy, &sx, &sy) && sy == row) {
            return oy;
        }
    }
    return -1;
}

static void panels_page(void)
{
    numbered();
    rect(0, 0, 95, 157, BOARD_FRAME); /* the board's frame */
    rect(95, 24, 232, 157, 0x243148u); /* the stock */
    rect(8, 160, 248, 161, 0x212121u);
    rect(8, 161, 248, 162, 0xffffffu); /* the help box */
    rect(8, 190, 248, 191, 0xffffffu);
}

/* A panel dragged by touch across the board's repeated rows: drawn whole, its label right above it, and
 * nothing else on the page moved. */
static void test_panels_held(void)
{
    KhdaysLowerLayout l = {0};
    KhdaysLowerHeld h = {0};
    int lf, ll, pf, pl;
    uint8_t(*plain)[OUT_W][4] = (uint8_t(*)[OUT_W][4])malloc(sizeof(out));
    panels_page();
    CHECK(lay(&l) == KHDAYS_LOWER_PANELS);
    khdays_lower_held_note(&h, &l, &pic); /* no finger down */
    memcpy(before, out, sizeof(out));
    /* over the board's top row: the label above the repeated row 22, most of the panel below it */
    rect(30, 8, 50, 16, HELD_LABEL);
    rect(32, 16, 48, 32, HELD_PANEL);
    khdays_lower_draw(&l, &pic, &out[0][0][0], OUT_W * 4);
    CHECK(column_rows(40, HELD_PANEL, &pf, &pl) > 16 * SCALE); /* as laid out: row 22 repeated, the panel's */
    khdays_lower_held_draw(&h, &l, &pic, 40, 24, &out[0][0][0], OUT_W * 4);
    CHECK(column_rows(40, HELD_LABEL, &lf, &ll) == 8 * SCALE);
    CHECK(column_rows(40, HELD_PANEL, &pf, &pl) == 16 * SCALE);
    CHECK(pf == ll + 1);
    CHECK(pl == display_row(&l, 40, 32) - 1); /* its rows in the grid where they were */
    CHECK(column_kept(10) && column_kept(80) && column_kept(150));
    /* the finger on the board's tabs, or the band changed away from it too (dimmed): drawn as laid out */
    khdays_lower_draw(&l, &pic, &out[0][0][0], OUT_W * 4);
    memcpy(plain, out, sizeof(out));
    khdays_lower_held_draw(&h, &l, &pic, 40, 10, &out[0][0][0], OUT_W * 4);
    CHECK(memcmp(plain, out, sizeof(out)) == 0);
    rect(85, 2, 92, 6, 0x00ff00u);
    khdays_lower_draw(&l, &pic, &out[0][0][0], OUT_W * 4);
    memcpy(plain, out, sizeof(out));
    khdays_lower_held_draw(&h, &l, &pic, 40, 24, &out[0][0][0], OUT_W * 4);
    CHECK(memcmp(plain, out, sizeof(out)) == 0);
    rect(85, 2, 92, 6, BOARD_FRAME);
    rect(30, 8, 50, 32, BOARD_FRAME);
    /* below the grid: the label above it, the panel across the repeated row 152 */
    rect(30, 138, 50, 146, HELD_LABEL);
    rect(32, 146, 48, 158, HELD_PANEL);
    khdays_lower_draw(&l, &pic, &out[0][0][0], OUT_W * 4);
    khdays_lower_held_draw(&h, &l, &pic, 40, 150, &out[0][0][0], OUT_W * 4);
    CHECK(column_rows(40, HELD_LABEL, &lf, &ll) == 8 * SCALE);
    CHECK(column_rows(40, HELD_PANEL, &pf, &pl) == 12 * SCALE);
    CHECK(pf == ll + 1 && lf == display_row(&l, 40, 138));
    CHECK(column_kept(10) && column_kept(150));
    /* nothing kept for another screen */
    khdays_lower_held_forget(&h);
    khdays_lower_draw(&l, &pic, &out[0][0][0], OUT_W * 4);
    memcpy(plain, out, sizeof(out));
    khdays_lower_held_draw(&h, &l, &pic, 40, 150, &out[0][0][0], OUT_W * 4);
    CHECK(memcmp(plain, out, sizeof(out)) == 0);
    free(plain);
    khdays_lower_held_free(&h);
    khdays_lower_free(&l);
}

static void test_tutorials(void)
{
    KhdaysLowerLayout l = {0};
    numbered();
    rect(0, 14, DS_W, 15, 0x641c1fu); /* the header's red line */
    rect(0, 15, DS_W, 16, 0x000000u);
    rect(0, 16, DS_W, 17, 0x1c1c1cu); /* the frame's stripes */
    rect(0, 26, DS_W, 27, 0x969696u); /* its top edge */
    CHECK(lay(&l) == KHDAYS_LOWER_TUTORIALS);
    /* the gaps between entries grow alike, the entries keep their rows */
    CHECK(shown(&l, 100.5f, 48) >= 4 && shown(&l, 100.5f, 48) <= 5);
    CHECK(shown(&l, 100.5f, 160) >= 4 && shown(&l, 100.5f, 160) <= 5);
    CHECK(shown(&l, 100.5f, 40) == 1);
    CHECK(shown(&l, 100.5f, 191) == 1);
    khdays_lower_free(&l);
}

static void test_diary(void)
{
    KhdaysLowerLayout l = {0};
    numbered();
    rect(0, 0, DS_W, 2, 0x3e6c2eu); /* the backdrop's stripes */
    rect(0, 2, DS_W, 4, 0x487b37u);
    rect(0, 12, DS_W, 13, 0x789d40u); /* its plain green */
    rect(0, 188, DS_W, 190, 0x3e6c2eu);
    CHECK(lay(&l) == KHDAYS_LOWER_DIARY);
    CHECK(shown(&l, 100.5f, 32) >= 3 && shown(&l, 100.5f, 160) >= 3);
    rect(116, 8, 124, 14, 0x9f2c31u); /* scrolled: the up arrow over the plain green */
    CHECK(lay(&l) == KHDAYS_LOWER_DIARY);
    khdays_lower_free(&l);
}

static void test_panels(void)
{
    KhdaysLowerLayout l = {0};
    numbered();
    rect(0, 0, 95, 157, 0x525259u);    /* the board's frame */
    rect(95, 24, 232, 157, 0x243148u); /* the stock */
    rect(8, 160, 248, 161, 0x212121u);
    rect(8, 161, 248, 162, 0xffffffu); /* the help box */
    rect(8, 190, 248, 191, 0xffffffu);
    CHECK(lay(&l) == KHDAYS_LOWER_PANELS);
    /* the board grows above and below its grid; the stock's entries apart */
    CHECK(shown(&l, 50.5f, 22) >= 15 && shown(&l, 50.5f, 152) >= 15);
    CHECK(shown(&l, 150.5f, 24) >= 4 && shown(&l, 150.5f, 136) >= 4);
    CHECK(shown(&l, 150.5f, 191) == 1);
    /* the hand pointing at the board's top left cell, over its frame: still Panels */
    rect(0, 54, 13, 64, 0xffffffu);
    CHECK(lay(&l) == KHDAYS_LOWER_PANELS);
    /* and a panel dragged by touch over the frame above the grid: still Panels */
    rect(0, 12, 16, 28, 0xd04040u);
    CHECK(lay(&l) == KHDAYS_LOWER_PANELS);
    /* a panel dragged by touch over the stock's spot and the help box: the page is no longer told ... */
    {
        int x0, y0, x1, y1, rows;
        CHECK(shows(&l, 60.5f, 100.5f, &x0, &y0));
        rect(142, 146, 158, 166, 0xd04040u);
        khdays_lower_sample(&pic, ds, &rows);
        CHECK(khdays_lower_screen(ds, rows) == KHDAYS_LOWER_NONE);
        /* ... but a finger down holds its layout, and the touch's place with it */
        CHECK(khdays_lower_hold(&l, &pic, KHDAYS_LOWER_NONE, OUT_W, OUT_H, 1));
        CHECK(shows(&l, 60.5f, 100.5f, &x1, &y1) && x1 == x0 && y1 == y0);
        /* not once the finger is up, nor when another screen is told, nor on another display */
        CHECK(!khdays_lower_hold(&l, &pic, KHDAYS_LOWER_NONE, OUT_W, OUT_H, 0));
        CHECK(!khdays_lower_hold(&l, &pic, KHDAYS_LOWER_FIELD, OUT_W, OUT_H, 1));
        CHECK(!khdays_lower_hold(&l, &pic, KHDAYS_LOWER_NONE, OUT_W - 2, OUT_H, 1));
    }
    rect(142, 146, 158, 166, 0x243148u); /* the stock again */
    rect(142, 157, 158, 160, 0x000000u);
    rect(8, 160, 248, 161, 0x212121u);
    rect(8, 161, 248, 162, 0xffffffu);
    CHECK(lay(&l) == KHDAYS_LOWER_PANELS);
    /* ... but not with the frame's colour gone from two spots */
    rect(80, 146, 96, 160, 0xd04040u);
    CHECK(lay(&l) != KHDAYS_LOWER_PANELS);
    /* another screen laid out: nothing held */
    CHECK(!khdays_lower_hold(&l, &pic, KHDAYS_LOWER_NONE, OUT_W, OUT_H, 1));
    khdays_lower_free(&l);
}

/* A fade to white: all of the display that white, no bars; black keeps the DS's shape. */
static void test_plain(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    rect(0, 0, DS_W, DS_H, 0xefefefu);
    put(100, 100, 0xeeeeeeu);
    CHECK(lay(&l) == KHDAYS_LOWER_PLAIN);
    CHECK(out[10][100][0] == 0xef && shows(&l, 100.5f, 2.5f, &x, &y));
    rect(0, 0, DS_W, DS_H, 0x000000u);
    CHECK(lay(&l) == KHDAYS_LOWER_NONE);
    khdays_lower_free(&l);
}

/* The title: the DS's screen at the top, the copyright line's grey band longer under it. */
static void test_title(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    numbered();
    rect(0, 176, DS_W, 180, 0xffffffu);  /* the picture's white above the band */
    rect(0, 180, DS_W, DS_H, 0x868686u); /* the copyright line's band */
    CHECK(lay(&l) == KHDAYS_LOWER_TITLE);
    CHECK(shows(&l, 100.5f, 100.5f, &x, &y) && x == 100 && y == 100); /* the screen as it is, at the top */
    CHECK(shows(&l, 250.5f, 185.5f, &x, &y) && x == 250 && y == 185); /* the line's text where it was */
    CHECK(shows(&l, 200.5f, 215.5f, &x, &y) && x == 2 && y == 186);   /* the band's grey below */
    dim(60);                                                          /* fading in */
    CHECK(lay(&l) == KHDAYS_LOWER_TITLE);
    khdays_lower_free(&l);
}

/* A day's missions: the slots spaced apart below the day's card. */
/* The title once the artwork's rows without the sprites are there: the band at the bottom at its own size, the
 * artwork enlarged with its left side left out (its last column with anyone in it still shown), a bar at the
 * left edge at its own size -- its words as they are, its body over the artwork of its new place. */
#define TITLE_ROWS 116 /* lower_title.c ROWS_COUNT, from row 64 */
static uint8_t title_rows[TITLE_ROWS * SCALE][DS_W * SCALE][4];

static void test_title_tall(void)
{
    KhdaysLowerLayout l = {0};
    KhdaysLowerPicture tall = pic;
    const float extra = (float)(OUT_H - DS_H * SCALE) / SCALE, zoom = (180.0f + extra) / 180.0f;
    float bar_y;
    int rows, x, y, faded, moved;
    rect(0, 0, DS_W, 180, 0xffffffu);    /* the artwork: white ... */
    rect(200, 40, 251, 170, 0x203040u);  /* ... someone at its right, to column 250 ... */
    rect(126, 90, 140, 120, 0x202020u);  /* ... and something dark where the moved bar's end will lie */
    rect(0, 180, DS_W, DS_H, 0x868686u); /* the copyright line's band */
    memcpy(title_rows, picture[64 * SCALE], sizeof(title_rows)); /* the rows without the sprites */
    for (int c = 0; c < 136; ++c) {
        /* a bar over the white behind it, fading as the game's do (lower_title.c BODY_STEPS, LINE_STEPS): its
         * body letting a fifth through, then 0.08 more from each of ten columns; the line under it nothing as
         * far as column 84, then a fifteenth more from each of thirteen */
        static const int body_steps[10] = {26, 59, 78, 85, 91, 97, 103, 109, 116, 130};
        static const int line_steps[13] = {85, 90, 95, 99, 103, 106, 109, 113, 117, 120, 124, 127, 132};
        int body_keep, line_keep = 256, steps = 0;
        for (int i = 0; i < 10; ++i) {
            steps += c >= body_steps[i];
        }
        body_keep = 205 - steps * 205 / 10;
        for (int i = 0; i < 13; ++i) {
            line_keep -= c >= line_steps[i] ? 17 : 0;
        }
        const uint32_t body = (uint32_t)(255 - (255 - 0x40) * body_keep / 256);
        const uint32_t line = (uint32_t)(255 - (255 - 0x20) * line_keep / 256);
        rect(c, 97, c + 1, 111, body << 16 | body << 8 | body);
        rect(c, 111, c + 1, 112, line << 16 | line << 8 | line);
    }
    rect(20, 101, 100, 108, 0x101010u); /* its words, into the fading end */
    faded = picture[104 * SCALE][120 * SCALE][0];
    tall.overscan = &title_rows[0][0][0];
    tall.overscan_rows = TITLE_ROWS * SCALE;
    tall.overscan_pitch = DS_W * SCALE * 4;
    tall.overscan_row0 = 64;
    khdays_lower_sample(&tall, ds, &rows);
    CHECK(khdays_lower_screen(ds, rows) == KHDAYS_LOWER_TITLE);
    CHECK(khdays_lower_layout(&l, &tall, ds, rows, KHDAYS_LOWER_TITLE, OUT_W, OUT_H));
    khdays_lower_draw(&l, &tall, &out[0][0][0], OUT_W * 4);
    CHECK(l.screen == KHDAYS_LOWER_TITLE && l.want_rows == TITLE_ROWS && l.bars.count == 1);
    CHECK(l.bars.bar[0].r0 == 97 && l.bars.bar[0].r1 == 112);
    bar_y = l.bars.bar[0].out_y;
    CHECK(fabsf(bar_y - (104.5f * zoom - 7.5f)) < 0.01f);                                 /* at the artwork's row of it */
    CHECK(shows(&l, 100.5f, 185.5f + extra, &x, &y) && x == 100 && y == 185);            /* the band at its size */
    CHECK(shows(&l, 255.5f, 100.5f * zoom, &x, &y) && x == 250 && y == 100);             /* nobody left out */
    CHECK(shows(&l, 0.5f, 30.5f * zoom, &x, &y) && x >= 32 && x <= 33 && y == 30);       /* the left side is */
    CHECK(shows(&l, 10.5f, bar_y + 2.5f, &x, &y) && x == 10 && y == 99);                 /* the bar at the left edge */
    CHECK(shows(&l, 60.5f, bar_y + 5.5f, &x, &y) && x == 60 && y == 102);                /* ... its words too */
    /* its end past its words (column 120: 21/256 of the bar's 0x40 left), over the dark 0x20 of its new place
     * instead of the white: 21/256 of 0x40 and the rest 0x20, within the rounding */
    moved = out[(int)((bar_y + 7.5f) * SCALE)][120 * SCALE + 1][0];
    CHECK(faded > 230 && moved >= 0x20 && moved <= 0x20 + 8);
    /* the row over the band (the rows without the sprites may end a pixel short): the picture's own, not black */
    CHECK(shows(&l, 100.5f, 179.9f * zoom, &x, &y) && x == (int)(100.5f / zoom + 251.0f - 256.0f / zoom) && y == 179);
    /* fading in from black, the picture and its rows without the sprites alike: the same bar */
    for (int keep = 224; keep >= 64; keep -= 32) {
        for (int r = 0; r < DS_H * SCALE; ++r) {
            for (int c = 0; c < DS_W * SCALE; ++c) {
                for (int k = 0; k < 3; ++k) {
                    picture[r][c][k] = (uint8_t)(picture[r][c][k] * keep / (keep + 32));
                    if (r < TITLE_ROWS * SCALE) {
                        title_rows[r][c][k] = (uint8_t)(title_rows[r][c][k] * keep / (keep + 32));
                    }
                }
            }
        }
        khdays_lower_sample(&tall, ds, &rows);
        CHECK(khdays_lower_screen(ds, rows) == KHDAYS_LOWER_TITLE);
        CHECK(khdays_lower_layout(&l, &tall, ds, rows, KHDAYS_LOWER_TITLE, OUT_W, OUT_H));
        CHECK(l.bars.count == 1 && l.bars.bar[0].r0 == 97 && l.bars.bar[0].r1 == 112);
    }
    khdays_lower_free(&l);
}

static void test_day(void)
{
    KhdaysLowerLayout l = {0};
    numbered();
    rect(10, 9, 246, 37, 0x62191bu); /* the day's card */
    rect(8, 37, 248, 40, 0x000000u);
    rect(16, 40, 244, 41, 0x080808u);   /* the frame's top line */
    rect(224, 41, 240, 176, 0xa5a5acu); /* the scroll track */
    rect(240, 41, 248, 176, 0x212121u); /* the frame's edge */
    rect(116, 39, 124, 43, 0xc72434u);  /* the up arrow, over the line in a scrolled list */
    CHECK(lay(&l) == KHDAYS_LOWER_DAY);
    rect(224, 41, 240, 176, 0x242424u); /* the thumb elsewhere: the track's own grey */
    CHECK(lay(&l) == KHDAYS_LOWER_DAY);
    CHECK(shown(&l, 100.5f, 80) >= 5 && shown(&l, 100.5f, 144) >= 5); /* the rows between the slots */
    CHECK(shown(&l, 100.5f, 20) == 1);                                /* the card at its own size */
    dim(40);                                                          /* closing */
    CHECK(lay(&l) == KHDAYS_LOWER_DAY);
    khdays_lower_free(&l);
}

/* A logo on white: the bars white too, the logo at its size. */
static void test_backdrop(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    rect(0, 0, DS_W, DS_H, 0xffffffu);
    rect(60, 90, 200, 100, 0x404040u); /* the logo */
    CHECK(lay(&l) == KHDAYS_LOWER_BACKDROP);
    CHECK(out[4][500][0] == 0xff && out[OUT_H - 4][500][0] == 0xff);
    CHECK(shows(&l, 100.5f, 95.0f + 15.5f, &x, &y) && y >= 90 && y < 100);
    khdays_lower_free(&l);
}

/* Screens told while the game fades them: a mission list, the Load list lightened toward white. */
static void test_fades(void)
{
    KhdaysLowerLayout l = {0};
    numbered();
    rect(0, 14, DS_W, 15, 0x212121u);
    put(100, 14, 0x4a4a4au);
    rect(10, 20, 11, 180, 0x6b6b6bu);
    rect(9, 20, 10, 180, 0x4a4a4au);
    rect(232, 20, 248, 176, 0x6b6b6bu);
    rect(236, 172, 244, 175, 0x949494u);
    put(232, 175, 0x6b6b6bu);
    dim(209); /* the Thor's 87 and 121 */
    CHECK(lay(&l) == KHDAYS_LOWER_MISSIONS);
    numbered();
    rect(0, 14, DS_W, 15, 0x3c4a86u); /* the header's blue line, lightened */
    rect(0, 15, DS_W, 16, 0x2f2f2fu); /* the black under it, lightened */
    CHECK(lay(&l) == KHDAYS_LOWER_LOAD);
    khdays_lower_free(&l);
}

/* A display wider than 4:3 shows the DS's shape at its height, black beside it: none of the DS's rows
 * left out. */
#define WIDE_W ((DS_W + 64) * SCALE)
static uint8_t wide_out[DS_H * SCALE][WIDE_W][4];

static void test_wider_display(void)
{
    KhdaysLowerLayout l = {0};
    int x, y, rows;
    numbered();
    khdays_lower_sample(&pic, ds, &rows);
    CHECK(khdays_lower_layout(&l, &pic, ds, rows, khdays_lower_screen(ds, rows), WIDE_W, DS_H * SCALE));
    CHECK(l.screen == KHDAYS_LOWER_NONE);
    khdays_lower_draw(&l, &pic, &wide_out[0][0][0], WIDE_W * 4);
    CHECK(wide_out[100][4][0] == 0 && wide_out[100][4][3] == 255);                /* black beside it */
    CHECK(khdays_lower_touch(&l, 32 * SCALE + 2, 2, &x, &y) && x == 0 && y == 0); /* the first row, whole */
    CHECK(khdays_lower_touch(&l, 32 * SCALE + 2, DS_H * SCALE - 2, &x, &y) && x == 0 && y == DS_H - 1);
    CHECK(!khdays_lower_touch(&l, 4, 100, &x, &y));
    khdays_lower_free(&l);
}

/* The shop: above the help box enlarged, the lists' L and R icons in the corners at their own size, the
 * help box at its own size at the bottom; dimmed as it closes, still the shop. */
static void test_shop(void)
{
    KhdaysLowerLayout l = {0};
    int x, y;
    numbered();
    rect(0, 160, DS_W, 161, 0x9a5720u); /* the help box's border */
    rect(0, 161, DS_W, 191, 0x4d2b0au); /* its inside */
    rect(0, 191, DS_W, DS_H, 0x9a5720u);
    rect(18, 1, 31, 14, 0x4faa40u);   /* the L icon */
    rect(225, 1, 238, 14, 0x4faa40u); /* the R icon */
    CHECK(lay(&l) == KHDAYS_LOWER_SHOP);
    CHECK(shows(&l, 4.5f, 6.5f, &x, &y) && x == 20 && y == 6);       /* L in the corner */
    CHECK(shows(&l, 250.5f, 6.5f, &x, &y) && x == 234 && y == 6);    /* R in the other */
    CHECK(shows(&l, 30.5f, 215.5f, &x, &y) && x == 30 && y == 184);  /* the help box at its size */
    CHECK(shows(&l, 128.5f, 100.5f, &x, &y) && x == 128 && y < 100); /* the middle enlarged */
    CHECK(shows(&l, 30.5f, 100.5f, &x, &y) && x > 30);
    dim(60);
    CHECK(lay(&l) == KHDAYS_LOWER_SHOP);
    khdays_lower_free(&l);
}

/* New Game's difficulty page: the header and the text box at their own size, the panel between enlarged
 * about its middle, the backdrop in the rows left; through a fade still the page, laid out alike. */
static void new_game(void)
{
    rect(0, 0, DS_W, 14, 0x000000u);
    rect(0, 14, DS_W, 15, 0xe72c4du);    /* the header's line */
    rect(0, 15, DS_W, 16, 0x000000u);
    for (int y = 16; y < 136; ++y) {
        rect(0, y, DS_W, y + 1, 0x101010u + 0x040404u * (uint32_t)((y - 16) % 4)); /* the backdrop's stripes */
    }
    rect(34, 40, 222, 112, 0x808080u);   /* the panel */
    rect(0, 136, DS_W, 137, 0x484848u);  /* the divider, darker downward */
    rect(0, 137, DS_W, 138, 0x343434u);
    rect(0, 138, DS_W, 139, 0x282828u);
    rect(0, 139, DS_W, 140, 0x181818u);
    rect(0, 140, DS_W, DS_H, 0x000000u); /* the text box */
    rect(8, 146, 120, 152, 0xb2b2b2u);   /* its first line */
}

static void test_new_game(void)
{
    KhdaysLowerLayout l = {0};
    const float extra = (float)(OUT_H - DS_H * SCALE) / SCALE;
    int x, y;
    new_game();
    CHECK(lay(&l) == KHDAYS_LOWER_NEW_GAME);
    CHECK(shows(&l, 200.5f, 14.5f, &x, &y) && x == 200 && y == 14);                  /* the header at its size */
    CHECK(shows(&l, 60.5f, 148.5f + extra, &x, &y) && x == 60 && y == 148);          /* the text box at its size */
    CHECK(shows(&l, 128.5f, 76.5f + extra / 2.0f, &x, &y) && x == 128 && y == 76);  /* the panel's middle stays */
    CHECK(shows(&l, 8.5f, 76.5f + extra / 2.0f, &x, &y) && x > 8 && x < 34);        /* enlarged: less beside it */
    /* the backdrop in the rows left, its stripes in step: the row over the enlarged band's first is the
     * stripes' last, the row under its last their first */
    CHECK(shows(&l, 4.5f, 19.75f, &x, &y) && y == 16 && shows(&l, 4.5f, 19.25f, &x, &y) && y == 19);
    CHECK(shows(&l, 4.5f, 163.25f, &x, &y) && y == 135 && shows(&l, 4.5f, 163.75f, &x, &y) && y == 16);
    /* through its fades, a step at a time as the DS's brightness makes them: to black, and to white */
    for (int step = 1; step <= 14; ++step) {
        new_game();
        dim(255 * (16 - step) / 16);
        CHECK(lay(&l) == KHDAYS_LOWER_NEW_GAME);
        new_game();
        whiten(255 * step / 16);
        CHECK(lay(&l) == KHDAYS_LOWER_NEW_GAME);
    }
    /* without the divider's rows (another page under the same header): not New Game */
    new_game();
    rect(0, 136, DS_W, 140, 0x1c1c1cu);
    CHECK(lay(&l) != KHDAYS_LOWER_NEW_GAME);
    khdays_lower_free(&l);
}

/* A mission's review: its ruled rows apart, the header and the description box at their own size. */
static void test_review(void)
{
    KhdaysLowerLayout l = {0};
    numbered();
    rect(0, 159, DS_W, 160, 0x212121u); /* plain above the box */
    rect(8, 161, 248, 162, 0xffffffu);  /* the box's white lines */
    rect(8, 190, 248, 191, 0xffffffu);
    for (int r = 55; r < 152; r += 16) {
        rect(16, r, 230, r + 1, 0x5a5a5au); /* the rules */
        rect(16, r + 1, 230, r + 3, 0x212121u);
    }
    CHECK(lay(&l) == KHDAYS_LOWER_REVIEW);
    CHECK(shown(&l, 100.5f, 56) >= 5 && shown(&l, 100.5f, 136) >= 5); /* the rows under the rules repeated */
    CHECK(shown(&l, 100.5f, 10) == 1 && shown(&l, 100.5f, 175) == 1); /* header and box at their size */
    {
        /* under "Close the mission review?": the page laid out alike, the box whole and lower by half the rows
         * added, the rows it hides on the DS shown as the rule or the plain row over it */
        const float shift = (float)((OUT_H - DS_H * SCALE) / SCALE / 2);
        const int key = l.key;
        int x, y, beside;
        rect(0, 56, 16, 136, 0x212121u);    /* the page left of the box (the track right of it stays) */
        rect(16, 56, 240, 134, 0x3c3c3cu);  /* the box */
        rect(19, 134, 237, 136, 0x000000u); /* its shadow */
        rect(60, 62, 120, 68, 0xffffffu);   /* its question */
        CHECK(lay(&l) == KHDAYS_LOWER_REVIEW_ASK);
        CHECK(l.key == key);                                                     /* the track as the review's */
        CHECK(shows(&l, 100.5f, 10.5f, &x, &y) && x == 100 && y == 10);          /* the header as before */
        CHECK(shows(&l, 100.5f, 64.5f + shift, &x, &y) && x == 100 && y == 64);  /* the question, moved */
        CHECK(shows(&l, 100.5f, 134.5f + shift, &x, &y) && x == 100 && y == 134); /* the box's shadow */
        CHECK(shows(&l, 100.5f, 135.5f + shift, &x, &y) && x == 100 && y == 135);
        CHECK(shows(&l, 100.5f, 57.5f, &x, &y) && x == 100 && y == 54);          /* over the moved box: a plain row */
        CHECK(shows(&l, 100.5f, 155.5f, &x, &y) && x == 100 && y == 54);         /* under it too */
        CHECK(shows(&l, 100.5f, 161.5f, &x, &y) && x == 100 && y == 55);         /* and the rule the box hides */
        CHECK(shows(&l, 8.5f, 100.5f, &x, &y) && x == 8 && y == 88);             /* beside the box: the page's rows */
        CHECK(shows(&l, 242.5f, 100.5f, &x, &beside) && x == 242);               /* the track beside it ... */
        CHECK(shows(&l, 238.5f, 155.5f, &x, &y) && x == 238 && y == l.key);      /* ... and its hidden columns */
    }
    khdays_lower_free(&l);
}

static void test_short_display(void)
{
    KhdaysLowerLayout l = {0};
    int rows;
    field();
    khdays_lower_sample(&pic, ds, &rows);
    /* a display no taller than 4:3: the DS's shape */
    CHECK(khdays_lower_layout(&l, &pic, ds, rows, KHDAYS_LOWER_FIELD, OUT_W, DS_H * SCALE));
    CHECK(l.screen == KHDAYS_LOWER_NONE);
    khdays_lower_free(&l);
}

/* A repeated row's copies take its middle, the last of them (the row itself) its own finer rows: a row told plain at
 * its middle repeated whole would repeat the next row's edge the picture draws in its lower part. */
static void test_row_copies_middle(void)
{
    static const int gap[][2] = {{40, 1}};
    static KhdaysLowerPlace p;
    float sx, sy;
    int first = -1, last = -1;
    memset(&p, 0, sizeof(p));
    p.split = W;
    khdays_lower_spread(p.rows[0], H + 4, gap, 1);
    for (int y = 0; y < H + 4; ++y) {
        if (p.rows[0][y] == 40) {
            first = first < 0 ? y : first;
            last = y;
        }
    }
    CHECK(first == 40 && last == 44);
    for (int y = first; y < last; ++y) {
        khdays_lower_map_rows(&p, 10.5f, (float)y + 0.9f, &sx, &sy);
        CHECK(sy == 40.5f); /* a copy: the row's middle, wherever in the output row */
    }
    khdays_lower_map_rows(&p, 10.5f, (float)last + 0.9f, &sx, &sy);
    CHECK(sy > 40.85f && sy < 40.95f); /* the row itself, all of it */
    khdays_lower_map_rows(&p, 10.5f, 20.25f, &sx, &sy);
    CHECK(sy == 20.25f); /* a row not repeated */
}

/* A repeated row's copies leave out what only some of its like rows hold (a NEW mark starting on it, a panel held over
 * the board), taking that column from the nearest like row instead; a frame's line going down through it goes on. */
static uint32_t marks[W * H];
static void mark_rect(int x0, int y0, int x1, int y1, uint32_t rgb)
{
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            marks[y * W + x] = rgb;
        }
    }
}

static void test_plain_copies(void)
{
    static KhdaysLowerPlace p;
    int gaps[6][2], slot;
    /* a list: plain ground, a frame's line down column 2, a rule over each entry, NEW on three of six entries (the
     * second's over the frame's line) */
    memset(&p, 0, sizeof(p));
    mark_rect(0, 0, W, H, 0x212121u);
    mark_rect(2, 0, 3, H, 0x6b6b6bu);
    for (int i = 0; i < 6; ++i) {
        gaps[i][0] = 56 + 16 * i;
        gaps[i][1] = 1;
        mark_rect(10, 55 + 16 * i, 190, 56 + 16 * i, 0x5a5a5au);
    }
    for (int i = 1; i <= 3; ++i) {
        mark_rect(i == 1 ? 2 : 4, 56 + 16 * i, 17, 65 + 16 * i, 0xf0e040u);
    }
    p.split = 200;
    khdays_lower_spread(p.rows[0], H + 31, (const int(*)[2])gaps, 6);
    CHECK(khdays_lower_plain_copies(&p, marks, H + 31) > 0);
    slot = p.copy_slot[0][72];
    CHECK(slot > 0);
    if (slot > 0) {
        CHECK(p.copy_from[0][slot - 1][8] == 57);  /* the NEW mark's column: the nearest row without it */
        CHECK(p.copy_from[0][slot - 1][2] == 57);  /* the frame's line under the mark: from a row where it goes on */
        CHECK(p.copy_from[0][slot - 1][100] == 0); /* the plain ground: the row itself */
    }
    CHECK(p.copy_slot[0][56] > 0 && p.copy_from[0][p.copy_slot[0][56] - 1][8] == 0); /* a row without the mark */

    /* a board: its rows above and below the grid repeated, a panel held over the upper one */
    {
        static const int board[][2] = {{22, 1}, {152, 1}};
        memset(&p, 0, sizeof(p));
        mark_rect(0, 0, W, H, 0x525259u);
        mark_rect(40, 10, 56, 40, 0x40e0f0u);
        p.split = W;
        khdays_lower_spread(p.rows[0], H + 31, board, 2);
        khdays_lower_plain_copies(&p, marks, H + 31);
        slot = p.copy_slot[0][22];
        CHECK(slot > 0 && p.copy_from[0][slot - 1][45] == 153); /* the held panel's columns: the other plain row */
        CHECK(slot > 0 && p.copy_from[0][slot - 1][70] == 0);
    }
}

/* Laid out, the Panels page's stock: a NEW mark drawn its own height, and a touch on a copy of its row still that
 * row (the copies are drawn from another, not laid out from it). */
static void test_plain_copies_drawn(void)
{
    KhdaysLowerLayout l = {0};
    const int col = 100 * SCALE + SCALE / 2; /* the NEW marks' column */
    int yellow = 0, on_row = 0, x, y;
    numbered();
    rect(0, 0, 95, 157, 0x525259u);    /* the board's frame */
    rect(95, 24, 232, 157, 0x243148u); /* the stock */
    for (int i = 0; i < 8; ++i) {
        rect(104, 39 + 16 * i, 228, 40 + 16 * i, 0x6a7ab0u);
    }
    for (int i = 1; i < 8; i += 2) {
        rect(97, 24 + 16 * i, 110, 32 + 16 * i, 0xf0e040u); /* NEW, on four of eight, from their entries' first row */
    }
    rect(8, 160, 248, 161, 0x212121u);
    rect(8, 161, 248, 162, 0xffffffu); /* the help box */
    rect(8, 190, 248, 191, 0xffffffu);
    CHECK(lay(&l) == KHDAYS_LOWER_PANELS);
    CHECK(l.copies);
    for (int oy = 0; oy < OUT_H; ++oy) {
        const uint8_t *px = out[oy][col];
        yellow += px[0] == 0xf0 && px[1] == 0xe0 && px[2] == 0x40;
        if (khdays_lower_touch(&l, col, oy, &x, &y) && y == 40) {
            ++on_row;
        }
    }
    CHECK(yellow == 4 * 8 * SCALE); /* four marks, eight DS rows each: none repeated */
    CHECK(on_row > SCALE);          /* the second entry's first row: its copies still touch it */
    khdays_lower_free(&l);
}

int main(void)
{
    test_row_copies_middle();
    test_plain_copies();
    test_plain_copies_drawn();
    test_unknown();
    test_field();
    test_field_map_rows();
    test_load();
    test_load_short();
    test_characters();
    test_groups();
    test_status();
    test_summary();
    test_missions();
    test_missions_grown();
    test_missions_seam();
    test_missions_pages();
    test_tutorials();
    test_diary();
    test_panels();
    test_panels_held();
    test_plain();
    test_title();
    test_title_tall();
    test_day();
    test_backdrop();
    test_fades();
    test_wider_display();
    test_shop();
    test_new_game();
    test_review();
    test_short_display();
    if (failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("lower layout: all checks passed\n");
    return 0;
}
