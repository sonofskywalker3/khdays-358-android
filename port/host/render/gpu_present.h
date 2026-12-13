/* The window's picture (gpu_present.c): the frames the game's thread hands over
 * (runtime/display/frame_package.h), drawn on the graphics card through an SDL GPU device, the window's
 * SDL_Renderer made on it so the settings menu draws as it always has; or through SDL's own renderer
 * when there is no card to use. Window's thread only. */
#ifndef KHDAYS_GPU_PRESENT_H
#define KHDAYS_GPU_PRESENT_H

#include "../app/profile.h"

#include <SDL3/SDL.h>
#include <stdint.h>

typedef struct KhdaysFramePackage KhdaysFramePackage; /* runtime/display/frame_package.h */

/* Makes the window's renderer: on a GPU device when one can be made (its backend logged), else SDL's
 * own; `notice` hears once why the card is not used. NULL when neither can be made. */
SDL_Renderer *khdays_present_open(SDL_Window *window, KhdaysNotice notice);

/* Lets go of the renderer and the device (the window stays). */
void khdays_present_close(void);

/* Whether the picture goes through the GPU device (the Video settings that
 * need the graphics card can be used). */
int khdays_present_gpu(void);

/* The graphics card stopped answering: nothing is drawn on it until the window makes the renderer
 * again, as for SDL_EVENT_RENDER_DEVICE_LOST (khdays_present_event). */
int khdays_present_lost(void);

/* What the window needs in the frame packages for the picture settings (KHDAYS_WANT_*): 0 at internal
 * resolution 1. */
int khdays_present_wants(void);

/* How wide the 3D lists should be, in DS pixels (256: the DS's; more in
 * widescreen): for khdays_host_frame_widen. */
int khdays_present_columns(void);

/* The scale the port's 2D is composed at (1 without it): the window's, or the 3D's when that is finer. */
int khdays_present_scale(void);
/* The scale the text drawn apart from the one-screen picture is made at, or 0 (text_overlay.h). */
int khdays_present_text_scale(void);

/* The window changed size: the "window" resolution and aspect follow it. */
void khdays_present_resized(void);

/* The newest frame: from a package, or (khdays_host_present) the upper and
 * the lower screen one after the other, 256x192 each. */
void khdays_present_package(const KhdaysFramePackage *package);

/* The 3D at the monitor's rate: whether the newest package is drawn again at each refresh
 * (picture_pace smooth), the 3D placed between two of the latest logic frames at the game's time a steady
 * while ago (a logic frame and the longest the latest took to reach the window). Returns 0 when there is
 * nothing new to draw. */
int khdays_present_smooth(void);

/* Whether presenting waits for the screen's refresh (VSync): on while the window draws on its own time (the
 * smooth pace, a movie, a moving backdrop...), off while it draws only the game's pictures as they come, so
 * that neither a press nor a picture waits in the swapchain. */
void khdays_present_wait_for_refresh(int wait);
int khdays_present_refresh(void);

/* The smooth pace without VSync (the screen's lock holding): each package drawn as it comes, and the
 * refreshes between packages (a screen faster than 60 Hz) drawn when due -- the ms until the next of them,
 * at most `most` (`most` when none is to come). */
int khdays_present_smooth_unblocked(void);
int khdays_present_between_due_ms(int most);

/* An animated backdrop (the title's) moves at the display's pace even when a still menu sends no
 * frames: whether the latest picture has one, and drawing the newest package again for it (not while the
 * game's own frames keep coming: each draws it, its motion with it). */
int khdays_present_backdrop_moving(void);
int khdays_present_refresh_backdrop(void);

/* The one-screen situation still settling while the game sends no frames (onescreen.h): whether the
 * newest package is to be decided and drawn again, and that drawing, once a VBlank has passed. */
int khdays_present_settling(void);
int khdays_present_refresh_settling(void);
/* Whether the newest package is not drawn yet (a VBlank between two views of the 3D on both screens,
 * gfx_render.h khdays_gfx_render_waits): the window looks again each VBlank, as while settling. */
int khdays_present_waiting(void);

/* The newest package drawn again now, for what its picture's composition depends on having changed. */
void khdays_present_refresh_now(void);

/* Whether the latest one-screen picture has a settings button of its own (an animated backdrop's
 * `button open_settings`), and whether a window point (SDL's mouse coordinates) is on one. */
int khdays_present_settings_button(void);
int khdays_present_settings_button_at(float x, float y);

/* Whether a window point (0..1 of the window's width and height) shows the lower screen in the latest one-screen
 * picture, and which of its dots (ui/composition.h khdays_composition_touch on the picture's shapes as they
 * were drawn): where a finger is the DS's stylus (host/app/devices.c). The side-by-side and stacked pictures
 * are not placed by shapes: 0 there, for now. */
int khdays_present_stylus_at(float nx, float ny, int *ds_x, int *ds_y);

/* Video: Show FPS. Whether it is on, and the pictures shown a second, measured over the last half
 * second (the game's own frames are not shown: players took them for the frame rate). */
int khdays_present_fps(int *pictures);
void khdays_present_screens(const uint32_t *upper_then_lower);

/* The window's drawing of a picture (redraw): how long it took, and how long presenting it waited (for
 * the graphics card and the display) -- the session log's timings while the Moogle Shop shows. */
void khdays_present_redraw_took(uint64_t drawing_ns, uint64_t presenting_ns);

/* The picture settings, from the next frame drawn. */
void khdays_present_set_video(const KhdaysVideo *video);

/* Auto (auto_quality.h): a pair measured or stepped down since last asked, for the settings file: 1 and the
 * video's auto_upper, auto_lower, auto_fps and auto_card copied into `into`. */
int khdays_present_take_auto(KhdaysVideo *into);
/* Auto's line for the corner (testing, the pair kept, a step down): 1 and the text. */
/* Whether Auto is testing now: its notice stays up until the result's replaces it. */
int khdays_present_auto_testing(void);
int khdays_present_take_notice(char *text, int size);

/* Draws the picture; the caller draws the settings menu over it and
 * presents. */
void khdays_present_draw(void);
/* Whether the window shows the one-screen picture of the last frame made. */
int khdays_present_one_picture(void);
/* Whether one of the port's own screens (the save list, the theater, the rooms, Mission Mode's
 * character select) covered the whole window last frame: with the lower screen on a second display,
 * that display then shows the mark, not the game's page under the port's screen. */
void khdays_present_port_screen(int covered);
/* After the port's screens are drawn: whether one of them hides all the game shows (the save and load pages).
 * While one does, the game's pictures are not made. 1: that one has gone and the window has the game's newest
 * picture now instead of an old one; the port's screens are to be drawn over it again. */
int khdays_present_page_covers(int covers);
/* A picture of the port's own for the second display, in the lower screen's place: `draw` draws it over the
 * whole render target (width x height) and returns 1, or 0 when there is none now (NULL: never). Called each
 * picture after the port's screens; nothing without a second display. */
void khdays_present_lower_page(int (*draw)(SDL_Renderer *renderer, int width, int height));

/* A render event: after a device reset the picture is uploaded again; after a lost device the
 * renderer is made again. Returns the renderer to use from now on (`*renewed` set when new: the
 * caller's textures for the old one are gone). */
SDL_Renderer *khdays_present_event(const SDL_Event *event, int *renewed);

/* A picture was drawn for the game but none reaches the window (`why`, for the log: its surface is away, or the
 * window is hidden or minimized, where SDL's renderer presents nothing): SDL's Vulkan backend lets go of what
 * its finished commands held -- their descriptor sets, the buffers and pictures released meanwhile -- only when
 * a picture is presented to a window, so the commands of every picture drawn meanwhile would stay, a few
 * hundred KB each, until the card's driver had no memory left. Waits for the card and lets them go. */
void khdays_present_unshown(const char *why);

/* After each present of SDL's renderer: its Vulkan present loses the device at the swapchain, logs it and still
 * says the picture was shown, and none of the port's own calls fails after, so the picture stood still for good
 * while the game went on (a Mali, 2026-11-20). SDL's error naming a lost card, the device counts as lost
 * (khdays_present_lost) and the window makes the renderer again. */
void khdays_present_shown(void);

/* Android: the window's surface came again after going (another app over the game, then back). The
 * swapchain is made again on it, the one of the surface that went let go first; SDL's own remaking
 * waits for the driver to say the surface was lost, and a Mali phone showed only black instead. If no
 * swapchain can be made, the renderer is made again as for a lost device (khdays_present_lost).
 * Returns 0 when the surface has no size yet: asked again before a frame is drawn. */
int khdays_present_new_surface(void);

#endif
