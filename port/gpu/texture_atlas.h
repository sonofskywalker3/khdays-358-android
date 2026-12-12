/* The textures a 3D list draws, decoded (texdecode.h) into one picture: the graphics card then takes a texel with
 * one read, where the DS's formats need up to five and their unpacking at every pixel. A texture is decoded when
 * first asked for, and again only when its bytes or its palette's changed. Plain C: the host copies the changed
 * rectangles to the card (host/render/gpu_raster3d.c). One thread. */
#ifndef KHDAYS_GPU_TEXTURE_ATLAS_H
#define KHDAYS_GPU_TEXTURE_ATLAS_H

#include <stdint.h>

#define KHDAYS_ATLAS_W 2048
#define KHDAYS_ATLAS_H 1024

/* The memory the textures are in: the texture slots (512 KB) and the palette slots (96 KB), and for each 16 KB page
 * a count that moves whenever its bytes change (runtime/display/frame_package.h). */
typedef struct KhdaysAtlasSource {
    const uint8_t *tex, *palette;
    const uint32_t *tex_version, *palette_version;
} KhdaysAtlasSource;

/* What a texture's texels let through. */
enum {
    KHDAYS_ATLAS_WHOLE,  /* every one is opaque */
    KHDAYS_ATLAS_CUT,    /* each opaque or clear */
    KHDAYS_ATLAS_BLENDED /* some in between */
};

typedef struct KhdaysAtlasRect {
    int x, y, w, h;
} KhdaysAtlasRect;

/* Before each list: the memory its polygons read. Returns 0 when the picture has no memory (nothing is placed). */
int khdays_atlas_begin(const KhdaysAtlasSource *source);

/* The place of the texture of TEXIMAGE_PARAM `tex` and PLTT_BASE `pltt` (KHDAYS_ATLAS_PLACED, its first column / 8 in
 * bits 0-7, its first row / 8 in bits 8-15) and in *alpha what it lets through; 0 when it has none: too large, or no
 * room (the picture is then emptied before a later list). The repeat and flip bits of `tex` are the reader's. */
#define KHDAYS_ATLAS_PLACED 0x80000000u
uint32_t khdays_atlas_place(uint32_t tex, uint32_t pltt, int *alpha);

/* The picture, KHDAYS_ATLAS_W x KHDAYS_ATLAS_H, RGBA8: the 5 bits of a channel or alpha in the byte's upper bits,
 * repeated in its lower ones. */
const uint32_t *khdays_atlas_texels(void);
/* What changed in it since khdays_atlas_taken. */
const KhdaysAtlasRect *khdays_atlas_changed(int *count);
void khdays_atlas_taken(void);
/* Empties it: every texture is decoded, and changed, again (the card's copy was lost). */
void khdays_atlas_forget(void);
/* Frees it. */
void khdays_atlas_close(void);

#endif
