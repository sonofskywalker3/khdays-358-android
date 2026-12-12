/* The port's own 2D, composed on the graphics card (gfx_render.c): both screens of a frame package
 * composed from their descriptions (gfx/frame.h) by shaders/compose2d.hlsl -- the same code the CPU
 * runs in gfx/compose_cpu.c -- at N times the DS's resolution. Window's thread only. */
#ifndef KHDAYS_GFX_RENDER_H
#define KHDAYS_GFX_RENDER_H

#include <SDL3/SDL.h>

typedef struct KhdaysFramePackage KhdaysFramePackage; /* runtime/display/frame_package.h */

/* Creates the pipeline and buffers on `device`. Returns 0 (with the reason in
 * SDL_GetError) when it cannot. */
int khdays_gfx_render_open(SDL_GPUDevice *device);
void khdays_gfx_render_close(void);
/* The programs otherwise made the first time they are wanted (the 2D a DS dot at a time), made now: on a first
 * start, while "Compiling shaders" shows, instead of a still picture once the game runs. */
void khdays_gfx_render_make_the_rest(void);

/* Composes both screens of `package` (which must hold KHDAYS_WANT_2D) at
 * `scale` x 256 x 192 and submits the work. Engine A's 3D comes from the
 * package at 1x or, with `raster`, from gpu_raster3d.c's targets at `scale3d`
 * (drawn before by khdays_raster3d_rasterize): `scale`, or less when the 2D is
 * drawn finer than the 3D (the window's resolution over a lower internal one),
 * each output pixel then reading the 3D at its middle. Returns 0 (with the
 * reason in SDL_GetError) when it cannot. `scale` is engine A's (the 3D's) 2D
 * scale, `scale_b` engine B's: each screen composed at its own. */
int khdays_gfx_render_draw(const KhdaysFramePackage *package, int scale, int scale_b, int scale3d, int raster);

/* What the one-screen picture is made of: the situation's shapes (gfx/onescreen.h) and the colours
 * they make transparent (keys), the frame (KOS_*), the brightness rule (KOB_*), and the picture's width
 * in DS columns (the 3D's). */
typedef struct KhdaysOneScreenDraw {
    const uint32_t *shapes;
    int shape_count;
    const uint32_t *keys;
    int key_count;
    int frame;
    int rule;
    int columns;
    /* the composition's picture behind everything (ui/composition.h), or NULL; and its `hide3d all` */
    const uint8_t *backdrop;
    int backdrop_w, backdrop_h;
    float backdrop_ax, backdrop_ay;
    int backdrop_fit; /* inside the picture instead of covering it */
    int hide3d_all;
    int lower_whole; /* engine A, the lower screen, composed with its 3D (ui/composition.h) */
    /* The Moogle Shop's screens composed apart (ui/composition.h shop_*), and the camp's (the Files page's upper
     * screen, the Panels page's): by screen (0 the upper, 1 the lower), KHDAYS_SHOP_WANT_* bits, the layers its cut
     * leaves out, whether its normal one keeps the DS's fade, its 3D (at 1x) and is slid back by so many dots;
     * their size, in texels a DS dot (up to KHDAYS_SHOP_SCALE) */
    unsigned shop_screens[2], shop_cut_layers[2];
    int shop_fade[2], shop_with3d[2], shop_slide[2];
    int shop_scale;
    /* an animated picture's: the size that covers the picture, its ground (8-bit RGB) and this
     * frame's pieces (ui/composition.h KhdaysPiece), from the atlas `backdrop` is then */
    int animated;
    int picture_w, picture_h;
    uint32_t ground;
    const void *pieces;
    int piece_count;
} KhdaysOneScreenDraw;

/* Like khdays_gfx_render_draw, but for one screen: the screens are composed
 * without the 3D (KDF_SPLIT) at the DS's 256 columns, then the one picture is
 * made from them at `scale` (engine A's; engine B's screen composed at
 * `scale_b`) and the 3D at `scale3d` (with `raster`, as wide as one->columns). */
int khdays_gfx_render_draw_one(const KhdaysFramePackage *package, int scale, int scale_b, int scale3d, int raster,
                               const KhdaysOneScreenDraw *one);
/* Whether khdays_gfx_render_draw_one draws `one` as quads (gpu_pieces.h): an animated picture alone, as sharp as
 * the size shown (khdays_gfx_render_set_shown) whatever `scale` is. Whether the last picture was drawn so. */
int khdays_gfx_render_draws_quads(const KhdaysFramePackage *package, const KhdaysOneScreenDraw *one);
int khdays_gfx_render_drew_quads(void);
/* Frames passed without a picture (an HD video over them): no copy of an earlier one stands for a screen. */
void khdays_gfx_render_forget_kept(void);

/* Tests: 1, each pixel looks at every sprite (as KHDAYS_SPRITE_ROWS=all), 0 only at those its row
 * lists (the default). */
void khdays_gfx_render_every_sprite(int every);
/* Where the 2D is drawn finer than the 3D: 1 reads the 3D between its texels (smooth scaling), 0 the
 * nearest (sharp). */
void khdays_gfx_render_set_smooth_3d(int on);

/* 1: the one-screen picture's two sources are composed a DS pixel at a time and enlarged, when the frame has
 * no 2D graphics finer than the DS's ([video] fast_2d; auto: a weaker card, gpu_present.c window_cap_for). */
void khdays_gfx_render_set_coarse_2d(int on);
/* Whether the CPU composes the 2D (cpu_2d.h), the card only putting the 3D in: for a card far slower at it than the
 * CPU. A screen the CPU can't compose (a mod's tiles, a picture the card draws itself) is the card's as without it.
 * KHDAYS_CPU_2D=1 or 0 says it over this. */
void khdays_gfx_render_set_cpu_2d(int on);
/* Since the start: every DS screen composed, and those composed a DS pixel at a time (Fast 2D as it came out). */
void khdays_gfx_render_coarse_counts(unsigned *composed, unsigned *coarse);
/* [video] partial_2d and keep_screens: on one screen only the parts of the screens the picture's shapes read
 * are composed and its texels no shape reaches drawn without them; a screen whose 2D did not change is kept
 * from the picture before. Both on unless said. */
void khdays_gfx_render_set_savings(int partial, int keep);
/* 1: the pictures drawn from here on are composed whole, in one piece and anew, whatever the settings say, and
 * leave what is kept as it was: the picture the savings must give too (gpu_present.c, KHDAYS_GFX=savings). */
void khdays_gfx_render_set_reference(int on);

/* The size the window shows the draws that follow at, in window pixels a DS pixel. What is made larger
 * (the window's size rounded up, an internal resolution above it) is shrunk to it on the card
 * (shrink.hlsl), each pixel the average of the area under it. 0: as made. */
void khdays_gfx_render_set_shown(float pixels_per_ds_pixel);

/* The last one-screen picture made, as a texture of `renderer`, and its width
 * in DS columns (NULL if none). */
SDL_Texture *khdays_gfx_render_picture(SDL_Renderer *renderer, int *columns);

/* The Moogle Shop's screens (KhdaysOneScreenDraw shop_screens), composed apart from the one picture at up to
 * KHDAYS_SHOP_SCALE times the DS's size, the HD tiles and fonts in them (the CPU's composition has none): screen
 * `lower` (0 the upper) as the DS shows it (KHDAYS_SHOP_NORMAL: no 3D, opaque), or without the layers its cut
 * leaves out over a black backdrop (KHDAYS_SHOP_CUT_BLACK: its colours times how much they cover) or a white one
 * (KHDAYS_SHOP_CUT_WHITE: the two differ by what does not cover), as a texture of `renderer`, *scale its texels a
 * DS dot, *made a number that changes when it is composed anew. NULL when none is: never wanted, or not wanted in
 * the last picture that wanted some (the screens held as they were while none is: the list floating out). */
enum { KHDAYS_SHOP_NORMAL, KHDAYS_SHOP_CUT_BLACK, KHDAYS_SHOP_CUT_WHITE, KHDAYS_SHOP_VARIANTS };
#define KHDAYS_SHOP_WANT_NORMAL 1u
#define KHDAYS_SHOP_WANT_CUT 2u
#define KHDAYS_SHOP_SCALE 4
SDL_Texture *khdays_gfx_render_shop(SDL_Renderer *renderer, int lower, int variant, int *scale, unsigned *made);
/* Whether the last picture that wanted some made that one. */
int khdays_gfx_render_shop_made(int lower, int variant);

/* How many DS columns the last drawn screen of engine `engine` covers (256,
 * or more for engine A in widescreen). */
int khdays_gfx_render_columns(int engine);

/* The lower screen's rows from DS row `row0` on, `rows` of them (at most KHDAYS_ROWS_MAX; 0 none),
 * composed for the next frames with `layers_off` left out (compose.h KD_LAYERS_OFF): the rows a taller
 * second display shows past the DS's 192, or under its frame (host/screens/lower_layout.h). */
#define KHDAYS_ROWS_MAX 128
void khdays_gfx_render_set_lower_rows(int row0, int rows, uint32_t layers_off);

/* Those rows as the frame drawn last composed them (KHDAYS_FRAME_W x rows at `scale`), or NULL. */
SDL_GPUTexture *khdays_gfx_render_lower_rows(int *row0, int *rows, int *scale);

/* The last drawn screen of engine `engine`, as a texture of `renderer` (NULL if none). */
SDL_Texture *khdays_gfx_render_texture(SDL_Renderer *renderer, int engine);

/* With the 3D on both screens engine B's screen shows, as on the DS, the capture of engine A's picture
 * from the VBlank before (kept by the port): whether it shows, and that picture as a texture with its
 * width in DS columns (NULL when engine B's own screen should show). */
int khdays_gfx_render_captured_shown(void);
SDL_Texture *khdays_gfx_render_captured(SDL_Renderer *renderer, int *columns);

/* Whether package `p` is a frame of a screen blend the port takes at its own resolution: engine A
 * shows a VRAM bank and is drawn as its layers and 3D instead (the 3D rasterized as for its 3D). */
int khdays_gfx_render_capture_frame(const KhdaysFramePackage *p);

/* Whether package `p` is left undrawn at VBlank `now`, the screens staying as the package drawn before left
 * them: a VBlank between two views of the 3D on both screens (two_screens.h khdays_two_screens_waits) whose
 * package brings another 3D list than the one drawn last. Not one that shows a bank in engine A's place. */
int khdays_gfx_render_waits(const KhdaysFramePackage *p, unsigned now);

/* When (SDL's ns) the still the other screen shows gives way to engine B's own picture: a copy of engine A's
 * last picture kept as it left the screen at a change of scene. 0 when none shows. The window draws again then. */
Uint64 khdays_gfx_render_still_ends(void);

/* Reads back the last drawn screen of engine `engine` (2: the one-screen
 * picture, 3: the kept capture), waiting for the card: *width x *height
 * pixels as 0x00RRGGBB, to free with SDL_free. NULL on failure. */
uint32_t *khdays_gfx_render_read(int engine, int *width, int *height);

#endif
