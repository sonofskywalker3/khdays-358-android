/* The 3D list drawn by the graphics card's own rasterizer (gpu_native3d.c, shaders/native3d*.hlsl,
 * docs/RENDERING.md "The native 3D"), into raster3d's two targets: the polygons up to the first native
 * sequence (those from it on are raster3d.hlsl's, which resumes from the targets); a mod model's clip volumes
 * among them in a pass of their own before (native3d_clip.hlsl). Window's thread only. */
#ifndef KHDAYS_GPU_NATIVE3D_H
#define KHDAYS_GPU_NATIVE3D_H

#include <SDL3/SDL.h>

struct KhdaysG3dList;

/* Makes the shaders on `device`. Returns 0 (with the reason in SDL_GetError) when it cannot: then
 * raster3d.hlsl draws everything. */
int khdays_native3d_open(SDL_GPUDevice *device);
void khdays_native3d_close(void);

/* What a picture is drawn with (gpu_raster3d.c fills it from the frame package). */
typedef struct KhdaysNative3dFrame {
    int scale, width, height; /* N, the targets' size in pixels */
    int origin_x;             /* the DS column of the targets' first */
    uint32_t disp3dcnt, swap_params, alpha_ref, clear_color, clear_depth;
    uint32_t smooth; /* raster3d's: bit 0 texture smoothing, bit 1 screen space stretched */
    uint32_t fine;   /* colours in 8 bits a channel */
    uint32_t toon[16];
    SDL_GPUTexture *atlas; /* the decoded textures (gpu/texture_atlas.h, begun for this list), or NULL */
} KhdaysNative3dFrame;

/* Keeps the targets of a second size aside (1) while the 3D is drawn at two sizes a frame (the HUD apart,
 * gpu_raster3d.h), or lets them go (0, the default). */
void khdays_native3d_keep_two(int on);

/* How many of `list`'s polygons it draws: those before the first it cannot, a native sequence, or a mod's
 * clip volume while the clear image is on (`disp3dcnt`) (raster3d.hlsl draws them
 * and what follows; the clip volumes among those drawn here still cut its polygons). Polygons with one of the
 * `hidden` flags are drawn by no one and do not stop it. */
int khdays_native3d_count(const struct KhdaysG3dList *list, int32_t hidden, uint32_t disp3dcnt);

/* Gets the first `count` polygons of `list` ready to draw for `frame`, those with a `hidden` flag left out:
 * the triangles' corners (their bytes in *corner_bytes, to upload with khdays_native3d_upload), the
 * pipelines and targets they need. Returns 0 (with the reason in SDL_GetError) when it cannot. */
int khdays_native3d_prepare(const struct KhdaysG3dList *list, int count, int32_t hidden,
                            const KhdaysNative3dFrame *frame, uint32_t *corner_bytes);

/* Where the decoded texture a prepared polygon is drawn with is (khdays_atlas_place), 0 when it is drawn without:
 * the caller gives it to the card as the polygon's `shadow`, which only a shadow's polygon has another use for. */
uint32_t khdays_native3d_place(int polygon);

/* Whether the prepared polygons have clip volumes among them: the native 3D lays the coat's inside, and
 * raster3d.hlsl drawing the rest of the list does not lay it again (its `resume`, bit 1). */
int khdays_native3d_clips(void);

/* The corners (khdays_native3d_prepare's bytes), to copy into the caller's transfer buffer. */
const void *khdays_native3d_corners(void);

/* Uploads the corners from `upload` at `offset`, in the caller's copy pass. */
void khdays_native3d_upload(SDL_GPUCopyPass *copy, SDL_GPUTransferBuffer *upload, uint32_t offset, uint32_t bytes);

/* Records the drawing of the prepared polygons into `*cmdp`, from the list's buffers (raster3d's), into
 * `color3d` and `attr3d`; `shadow_masks` the enhanced character shadows' masks its receivers read (NULL without
 * any). The drawing is submitted and the rest recorded into a new command buffer, left in
 * `*cmdp` for the caller to go on with and submit (NULL when none could be had). */
void khdays_native3d_draw(SDL_GPUCommandBuffer **cmdp, const KhdaysNative3dFrame *frame, SDL_GPUBuffer *polys,
                          SDL_GPUBuffer *verts, SDL_GPUBuffer *vram, SDL_GPUBuffer *hd, SDL_GPUBuffer *shadow_masks,
                          SDL_GPUTexture *color3d, SDL_GPUTexture *attr3d);

#endif
