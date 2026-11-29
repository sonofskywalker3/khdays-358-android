/* The screens lower_layout.h lays out: how each is told from its pixels, and where each display point
 * (in the taller picture's DS dots) takes the DS screen's (lower_screens.c, the designs in
 * docs/LOWER_DISPLAY.md). */
#ifndef KHDAYS_LOWER_SCREENS_H
#define KHDAYS_LOWER_SCREENS_H

#include "lower_layout.h"

#include <stdint.h>

#define KHDAYS_LOWER_ROWS_MAX 320 /* the taller picture's rows, in DS dots, at most */
#ifndef KHDAYS_LOWER_COPY_ROWS
#define KHDAYS_LOWER_COPY_ROWS 16 /* a band's repeated rows lower_pages.c's plain copies looks at, at most */
#define KHDAYS_LOWER_COPY_W 256   /* the DS's columns (lower_layout.h KHDAYS_LOWER_DS_W) */
#define KHDAYS_LOWER_COPY_H 192   /* its rows (KHDAYS_LOWER_DS_H) */
#endif

typedef struct KhdaysLowerPlace KhdaysLowerPlace;
struct KhdaysLowerPlace {
    /* Where (ox, oy) of the taller picture takes the DS screen's (sx, sy); rows from 192 on are those
     * the game drew past its screen. 0: black. */
    int (*map)(const KhdaysLowerPlace *place, float ox, float oy, float *sx, float *sy);
    float out_h; /* the taller picture's height, DS dots */
    float extra; /* out_h - 192 */
    int top, foot;
    float zoom, cx;
    int16_t rows[3][KHDAYS_LOWER_ROWS_MAX]; /* a row's source in each of up to three column bands, split at
                                               `split` and (when not 0) `split2` */
    int split, split2;
    int seam;  /* a column repeated to widen the picture */
    int cut;   /* a list's scroll track: the row its added rows go in at */
    int empty; /* a list's extra rows: nothing the game drew, black instead */
    /* a challenge's list: the column its entries' rows repeat, by the row in the sampled DS pixels (0: `seam`) */
    int16_t row_seam[KHDAYS_LOWER_ROWS_MAX];
    /* extra rows it shows (a source row of KHDAYS_LOWER_ROWS + DS row): DS rows from row0, `rows` of them,
     * composed with layers_off's layers left out; row_count is how many (compose.h KD_LAYERS_OFF) */
    int row0, row_count;
    uint32_t layers_off;
    int rows_optional; /* laid out without them (row_count 0) until they come, not in the DS's shape */
    /* the copies of a band's repeated rows (khdays_lower_plain_copies): a repeated row's slot + 1 (0: none), and
     * each slot's source row + 1 a column at a time (0: the row itself) where the row holds what it seldom does;
     * drawn so (lower_layout.c), the map itself and the touches it takes back left as the rows are spread */
    uint8_t copy_slot[3][KHDAYS_LOWER_COPY_H];
    int16_t copy_from[3][KHDAYS_LOWER_COPY_ROWS][KHDAYS_LOWER_COPY_W];
    KhdaysLowerBars bars; /* the title's (lower_title.c) */
};

/* The map of the screens whose rows are spread (lower_pages.c), and whether a point of it is a repeated row's copy. */
int khdays_lower_map_rows(const KhdaysLowerPlace *p, float ox, float oy, float *sx, float *sy);
int khdays_lower_row_copy(const KhdaysLowerPlace *p, float ox, float oy);

/* KHDAYS_LOWER_* of the DS's pixels (lower_layout.h khdays_lower_sample). */
/* A touch `at` (0 to 1) down a list on the display, on its scroll track from DS column ds_x: the row of the game's. */
void khdays_lower_list_track_touch(int ds_x, float at, int *ds_y);

int khdays_lower_screens_tell(const uint32_t *ds, int ds_rows);

/* The title (lower_title.c): whether the DS's pixels show it; its place, with its bars measured when `ds` holds
 * the rows asked again without the sprites; and the bars' fading ends drawn over the display's pixels `out`
 * (width x height, as lower_layout.h khdays_lower_draw wrote them through the place's map). */
int khdays_lower_title_tell(const uint32_t *ds);
int khdays_lower_title_place(const uint32_t *ds, int ds_rows, KhdaysLowerPlace *place, int *key);
void khdays_lower_title_blend(const KhdaysLowerBars *bars, const KhdaysLowerPicture *picture, int width, int height,
                              uint8_t *out, int pitch);

/* Fills `place` for `screen` on a picture out_h DS dots high, and `key` with what it measured; 0 when
 * the screen cannot be laid out (it then keeps the DS's shape). */
int khdays_lower_screens_place(int screen, const uint32_t *ds, int ds_rows, float out_h, KhdaysLowerPlace *place,
                               int *key);

#endif
