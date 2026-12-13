/* A screen's 2D composed on the CPU at an output scale, for a card whose compute is too slow for it (records2d.h).
 * Plain C: the caller gives the rows to its threads (host/render/cpu_2d.h). */
#ifndef KHDAYS_GFX_COMPOSE_RECORDS_H
#define KHDAYS_GFX_COMPOSE_RECORDS_H

#include "describe.h"

#define KHDAYS_RECORD_WORDS 4

/* A picture a mod's tiles come from (runtime/mods/textures.h): as the card has it, info's bit 8 set when the smaller
 * copies follow its texels. */
typedef struct KhdaysRecordsSheet {
    const uint32_t *texels;
    uint32_t width, height, info;
} KhdaysRecordsSheet;
#define KHDAYS_RECORDS_SHEETS 4096 /* as many as a tile's word can name */

typedef struct KhdaysRecordsJob {
    const uint32_t *desc; /* as the card is sent it: KDF_SPLIT, KDF_FINE, KD_WIDE */
    const KhdaysGfxMemory *memory;
    const uint32_t *sprite_rows; /* 4 words for each of 256 rows: the sprites it may show */
    /* the mods' tiles: a word each 32 bytes of the engine's layers' memory and of its sprites' (runtime/mods/
     * tiles2d.h), and the pictures they name; NULL without any */
    const uint32_t *hd_bg, *hd_obj;
    const KhdaysRecordsSheet *sheets;
    int scale;                   /* output pixels a DS pixel, each way */
    int columns;                 /* 256, or the wider picture's */
    const int (*parts)[4];       /* what is composed: x0, y0, x1, y1, DS pixels; the rest is left as it is */
    int part_count;
    /* A screen the 3D is not in: its picture, RGBA8, columns x scale wide. Else NULL, and: */
    uint32_t *picture;
    /* a record a DS pixel, columns a row; those of the pixels not the same at every place (KR_PLACES) from
     * `places` on, scale x scale each. khdays_gfx_records_row takes them by `take` (its user's counter, any
     * thread): the first of `n` more, or -1 when there is no room. */
    uint32_t *records;
    int (*take)(void *user, int n);
    void *user;
} KhdaysRecordsJob;

/* Whether the CPU can compose the screen: nothing of it is drawn under the 3D's place by an element. */
int khdays_gfx_records_can(const uint32_t *desc, const KhdaysGfxMemory *memory);
/* Whether the 3D is in it (then `records`, else `picture`). */
int khdays_gfx_records_need_3d(const uint32_t *desc);

/* One job at a time: begin, then each row 0-191 once from any threads, then nothing. */
void khdays_gfx_records_begin(const KhdaysRecordsJob *job);
/* Composes DS row `row`; 0 when `take` had no room (the job is then of no use). */
int khdays_gfx_records_row(const KhdaysRecordsJob *job, int row);

/* Where nothing but the 3D shows, over the backdrop (only3d.h), the card can finish the screen without its records:
 * whether the description allows it, and whether a record (not of one place) is such a DS pixel's. */
int khdays_gfx_only3d_can(const uint32_t *desc);
int khdays_gfx_record_only3d(const uint32_t *record);
/* Whether the 3D changes nothing at any place of the DS pixel of `record`, one of `records`: shaders/final2d.hlsl's. */
int khdays_gfx_record_final(const uint32_t *records, const uint32_t *record, int scale);
/* Whether the description allows shaders/over2d.hlsl, and whether at every place of the DS pixel of `record` the 3D
 * changes nothing or lies over one plain colour (only3d.h kt_over); for the tests, the colour it gives a place there. */
int khdays_gfx_over_can(const uint32_t *desc);
int khdays_gfx_record_over(const uint32_t *desc, const uint32_t *records, const uint32_t *record, int scale);
uint32_t khdays_gfx_over_colour(const uint32_t *desc, const uint32_t *record, uint32_t p3);
/* What only3d.h needs of the description: KT_*, and whether the translucent 3D is laid over the backdrop. */
uint32_t khdays_gfx_only3d_form(const uint32_t *desc);
uint32_t khdays_gfx_only3d_blends(const uint32_t *desc);

/* For the tests: a DS pixel's colour by only3d.h, a record's colour with the 3D p3 there, and the composition's own at that place. */
uint32_t khdays_gfx_only3d_colour(const uint32_t *desc, uint32_t p3);
uint32_t khdays_gfx_record_colour(const uint32_t *desc, const uint32_t *record, uint32_t p3, int in3d);
uint32_t khdays_gfx_records_reference(const KhdaysRecordsJob *job, int x, int row, int fx, int fy, uint32_t p3);

#endif
