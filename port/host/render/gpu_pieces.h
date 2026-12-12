/* An animated picture (ui/composition.h KhdaysPiece: the HD title and its menus) drawn by the card's rasterizer,
 * each piece a quad, at the size it is shown. onescreen.hlsl makes the same picture texel by texel, at a whole
 * scale of the DS's that is then shrunk: on a Retroid Pocket Duo Lite (Adreno 610) the title took 125 ms so. */
#ifndef KHDAYS_HOST_GPU_PIECES_H
#define KHDAYS_HOST_GPU_PIECES_H

#include <SDL3/SDL.h>
#include <stdint.h>

typedef struct KhdaysPiecesDraw {
    SDL_GPUTexture *atlas; /* RGBA8, with the sampler usage */
    int atlas_w, atlas_h;
    const void *pieces; /* KhdaysPiece */
    int piece_count;
    uint32_t ground;             /* under them, 8-bit RGB */
    float scale, at_x, at_y;     /* the picture's texels to the target's */
    int picture_w, picture_h;    /* nothing of them is drawn outside it */
    uint32_t master;             /* MASTER_BRIGHT over the whole, 0 for none */
    int width, height;           /* the target's */
} KhdaysPiecesDraw;

/* Makes the pipelines; 0 (said, SDL_GetError) when the card refuses them. */
int khdays_gpu_pieces_open(SDL_GPUDevice *device);
void khdays_gpu_pieces_close(void);
/* Whether they can be drawn: made, and nothing refused since. */
int khdays_gpu_pieces_ready(void);
/* Draws the picture in `cmd`, outside any pass; 0 when something is refused (it is then never ready again). */
int khdays_gpu_pieces_draw(SDL_GPUCommandBuffer *cmd, const KhdaysPiecesDraw *d);
/* The last one drawn (SAMPLER usage), and its size. */
SDL_GPUTexture *khdays_gpu_pieces_texture(int *width, int *height);

#endif
