/* The window's picture (gpu_present.h): the GPU device with every shader format the build carries,
 * the window's renderer on it; both screens' 2D composed by gfx_render.c, engine A's 3D drawn by
 * gpu_raster3d.c, one screen decided by onescreen.c. A graphics card is required. Testing knobs
 * (KHDAYS_SHOTS_HD, KHDAYS_GFX=reference|check, KHDAYS_PROFILE): docs/RENDERING.md. */
#include "gpu_present.h"
#include "../app/devices.h"
#include "../app/instance.h"
#include "first_start_notice.h"
#include "gfx_render.h"
#include "gpu_hd.h"
#include "gpu_raster3d.h"
#include "../movies/movie_hd.h"
#include "../movies/movie_subtitles.h"
#include "text_overlay.h"
#include "../../runtime/menus/newgame.h"
#include "onescreen.h"
#include "onescreen_images.h"
#include "png_io.h"
#include "two_screens.h"
#include "auto_quality.h"
#include "../settings/settings_ui.h"
#include "../../ui/situation.h"
#include "../screens/ds_select_pages.h"
#include "../../ui/composition.h"
#include "../../ui/text.h"
#include "../../ui/minimap_beyond.h"
#include "../screens/movie_pause.h"
#include "../screens/ui_text.h"
#include "../screens/shop_screen.h"
#include "../../runtime/core/clock.h"
#include "../../runtime/core/events.h"
#include "../../runtime/display/frame_package.h"
#include "../../runtime/movies/movie_hd.h"
#include "../../runtime/core/session_log.h"
#include "../../runtime/mods/textures.h"
#include "../../gfx/g3d_interp.h"
#if defined(__ANDROID__)
#include "../android/bottom_screen.h"
#endif

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W KHDAYS_FRAME_W
#define H KHDAYS_FRAME_H

#define SHADER_FORMATS (SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)

static SDL_Window *window;
static SDL_GPUDevice *device; /* NULL before the window is made, and while it is remade */
#if defined(__ANDROID__)
static void bottom_release(void);
static void page_release(void);
#endif
static SDL_Renderer *renderer;
static SDL_Texture *screens;      /* the two screens, upper above lower */
static uint32_t shown[2 * W * H]; /* what it holds, to upload it again after a reset */
static KhdaysVideo video;
static KhdaysNotice notice;
static int said_backend;
static char card_line[320]; /* the graphics API, the card and its driver, for the session log */
static int card_logged;     /* card_line written to it */

/* The older HD path: engine A's screen at N x, and which screen it goes on. */
static int vsync_now = 1;     /* the renderer's VSync (khdays_present_wait_for_refresh) */
static int raster_ready;      /* gpu_raster3d.c opened on this device */
static SDL_Texture *hd;       /* this frame's, or NULL to show the 1x picture as it is */
static SDL_Texture *hd_movie; /* an HD video's picture, NV12 */
static int hd_movie_w, hd_movie_h;
static double hd_movie_time, hd_movie_fps; /* the picture's time and its file's rate, for its subtitles */
static float hd_movie_level = 1.0f;        /* how much of it shows through its fades */
static int hd_upper;                       /* engine A is the upper screen */
static int hd_columns;                     /* its width in DS pixels (256 is the DS's) */
static int columns;                        /* the picture's width now, in DS pixels (the logical presentation's) */
static int refused_scale;                  /* a scale the device could not make (reported once) */
static int window_scale_cap;               /* the most "window" makes on this device (0: no limit) */
#define OLDER_ADRENO_BELOW 700             /* window_cap_for: Adreno models below this are capped */
#define OLDER_ADRENO_WINDOW_CAP 2
#define ANDROID_2D_CAP 4 /* scale2d_now: the 2D's scale on one Android display at most (never below the 3D's) */
#define ANDROID_WEAK_2D_CAP 1 /* the same on a Mali or an older Adreno: the 3D's, as before 0.1.5 */
#if defined(__ANDROID__)
static int android_2d_cap = ANDROID_2D_CAP;  /* scale2d_now's cap on Android (window_cap_for) */
#endif
static int weaker_card; /* a Mali or an older Adreno (window_cap_for) */
/* [video] fast_2d = auto: on for a weaker card but a Mali-G57. On the TCL's Mali-G57 (driver 32.1.0) a scene's
 * first picture lost the graphics device in 8 of 30 runs with Fast 2D (the new game's dialog scene after DAY 7), in
 * 1 of 32 without; it gained about 5 pictures a second in dialog scenes there (49-54 against 44-49). The Air Mini's
 * Mali-G76 (driver 26.0.0) lost it in none of 8 with Fast 2D at the same place, and gains with it (2x: 49 -> 54).
 * On the older Adrenos it halves the 2D's cost (the Tab A9+'s field: 47 ms -> 22 ms). On by hand it stays on. */
static int fast_2d_auto;
/* The 2D composed on the CPU (gfx_render.h khdays_gfx_render_set_cpu_2d). On the Retroid Pocket Duo Lite's Adreno 610
 * the card took 750 ms a picture for the field's two screens at 2x, one of the CPU's threads 25 ms a screen; the Tab
 * A9+'s Adreno 619 takes 22 ms with Fast 2D. */
#define CPU_2D_ADRENO_MOST 612
static int cpu_2d_auto;
#define UNSHOWN_SAID_EVERY_MS 60000 /* khdays_present_unshown: its line in the log, at most this often */
#define NEW_SURFACE_TRIES 120         /* khdays_present_new_surface: turns of the loop (about 2 s) */

/* The graphics card stopped answering (a driver reset: D3D12's device removed, hung or reset, Vulkan's
 * lost). SDL's renderer does not notice on D3D12, so the port notices from its own calls' errors and
 * draws nothing until the window makes the renderer again. */
static int device_lost;
static int lost_scale, lost_times; /* the internal resolution it was lost at, and how often */
static int backend_change;         /* the Video section chose another graphics API: remake the renderer */

static int lost_error(void)
{
    const char *e = SDL_GetError();
    return e != NULL && (SDL_strstr(e, "0x887A0005") != NULL || SDL_strstr(e, "0x887A0006") != NULL ||
                         SDL_strstr(e, "0x887A0007") != NULL || SDL_strstr(e, "0x887A0020") != NULL ||
                         SDL_strstr(e, "0x887a0005") != NULL || SDL_strstr(e, "0x887a0006") != NULL ||
                         SDL_strstr(e, "0x887a0007") != NULL || SDL_strstr(e, "0x887a0020") != NULL ||
                         SDL_strstr(e, "VK_ERROR_DEVICE_LOST") != NULL);
}

static int scale_now(void);

static void check_lost(void)
{
    char last[2048];
    if (device_lost || !lost_error()) {
        return;
    }
    device_lost = 1;
    khdays_raster3d_recent(last, sizeof(last));
    fprintf(stderr, "host: the graphics card stopped answering (%s); the last 3D it was sent:\n%s", SDL_GetError(),
            last);
    fflush(stderr);
    khdays_log("graphics: the card stopped answering at internal resolution %d (%s); the last 3D:\n%s", scale_now(),
               SDL_GetError(), last);
    SDL_ClearError(); /* said: khdays_present_shown reads the error after every present, the new device's too */
}

void khdays_present_shown(void)
{
    check_lost();
}

int khdays_present_lost(void)
{
    return device_lost || backend_change;
}

static void layout(void); /* where the screens go, for the picture's width */

/* KHDAYS_GFX: the port's own 2D */
static int port2d_mode = -1;         /* 0 off, 1 port, 2 check */
static int port2d_ready;             /* gfx_render.c opened on this device */
static int port2d_drawn;             /* this frame's screens were drawn by it */
static int latest_waits;             /* the newest package is not drawn yet (package_waits) */
static Uint64 still_ends;            /* when the still a screen shows ends (khdays_gfx_render_still_ends), or 0 */
static int package_waits(const KhdaysFramePackage *p);
static int one_drawn;                /* and the one-screen picture made from them */
static int one_made;                 /* a one-screen picture has been made (the last one stays shown until the next) */
static int one_kind;                 /* how the frame's screens are shown on one screen (KHDAYS_SCREENS_*) */
static int presented_w, presented_h; /* the logical presentation set now */
static int port2d_upper;             /* the engine on the upper screen */
static int port_screen;              /* one of the port's own screens covered the window last frame */
static int page_covers;              /* a page of the port hides the game's pictures (khdays_present_page_covers) */
static int under_page;               /* the newest package was not made for it */
static int picture_due;              /* the settings changed: a picture made with them, even under a page */
#if defined(__ANDROID__)
static KhdaysVideo given_video; /* the settings as given, before the second display's say */
static int two_displays;        /* they were applied with the lower screen on a display of its own */
/* With the lower screen on a display of its own, the title (its boot logos, its menu, the new game's
 * dialogs) is made as on one screen: a mod's HD title then shows on the upper display, the lower one
 * black (asked for on 2026-10-21: the menu's options on one screen only). Without such a mod the two
 * screens show as the DS's. */
static int title_one;

static int title_screens(const KhdaysFramePackage *p)
{
    const KhdaysSituationInputs *in = &p->situation;
    return in->taken && in->title_valid &&
           (in->title_shown || in->title_logo || in->title_newgame || in->title_passing);
}

#endif
static struct {
    int frames;
    unsigned long long pixels;
} port2d_check;

static int port2d_wanted(void)
{
    if (port2d_mode < 0) {
        const char *v = SDL_getenv("KHDAYS_GFX");
        port2d_mode = v != NULL && SDL_strcmp(v, "reference") == 0 ? 0
                      : v != NULL && SDL_strcmp(v, "check") == 0   ? 2
                                                                   : 1;
    }
    return port2d_mode;
}

/* KHDAYS_PROFILE */
static int profile;
static uint32_t last_frame;
static struct {
    int frames, hd_frames, not_drawn;
    double hd_ms, hd_max_ms;
} stats;

/* KHDAYS_SHOTS_HD: each frame asked, taken at the first frame presented from it on (a frame showing what the last
 * one did is not presented) */
typedef struct {
    uint32_t frame;
    int taken;
    int after; /* KHDAYS_SHOTS_BETWEEN: the pictures after it still to be taken */
} Shot;
static const char *shot_dir;
static Shot *shots;
static int shot_count;
/* KHDAYS_SHOTS_BETWEEN=1: of a frame asked, also the next five pictures, drawn from the same two game frames (no
 * newer one taken meanwhile) at 0, a quarter, a half, three quarters and all but all of the way (picture_pace
 * smooth), named frame_<n>_one_<k>_a<alpha x 1000>.png: the pictures the smoothing makes, whatever the timing */
static int shots_between;
static double picture_alpha; /* the picture being drawn's place between the two latest game frames (1: the newest) */

/* Wine or Proton (a Steam Deck, Linux): its ntdll names its version. */
static int under_wine(void)
{
    SDL_SharedObject *ntdll = SDL_LoadObject("ntdll.dll");
    int wine = 0;
    if (ntdll != NULL) {
        wine = SDL_LoadFunction(ntdll, "wine_get_version") != NULL;
        SDL_UnloadObject(ntdll);
    }
    SDL_ClearError();
    return wine;
}

/* The most "window" (the default internal resolution) makes on this graphics card: on Android an Adreno
 * older than the 700s (the AYN Odin's 630, a Snapdragon 845) draws the port's own 2D and the 3D at 2x
 * at about 45 pictures a second, at 3x about 21 and at the window's 5x about 8 (measured 2026-10-26), so
 * "window" stops at 2x there; a number chosen in the settings is kept as it is. 0: no limit. */
static int window_cap_for(SDL_GPUDevice *gpu)
{
#if defined(__ANDROID__)
    const char *name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(gpu), SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    const char *adreno = SDL_strstr(name, "Adreno");
    int model = 0;
    while (adreno != NULL && *adreno != '\0' && (*adreno < '0' || *adreno > '9')) {
        ++adreno;
    }
    if (adreno != NULL) {
        model = SDL_atoi(adreno);
    }
    fprintf(stderr, "host: the graphics card is %s\n", name[0] != '\0' ? name : "unnamed");
    /* the 2D composed finer than the 3D: a Mali-G57 got 11 fps at 4x and 30 at the 3D's 2x (the TCL, 2026-11-05) */
    android_2d_cap = SDL_strstr(name, "Mali") != NULL || (model > 0 && model < OLDER_ADRENO_BELOW) ? ANDROID_WEAK_2D_CAP
                                                                                                   : ANDROID_2D_CAP;
    weaker_card = android_2d_cap == ANDROID_WEAK_2D_CAP;
    fast_2d_auto = weaker_card && SDL_strstr(name, "Mali-G57") == NULL;
    cpu_2d_auto = model > 0 && model <= CPU_2D_ADRENO_MOST;
    if (model > 0 && model < OLDER_ADRENO_BELOW) {
        fprintf(stderr, "host: an older Adreno: the window's resolution stops at %dx\n", OLDER_ADRENO_WINDOW_CAP);
        return OLDER_ADRENO_WINDOW_CAP;
    }
#else
    (void)gpu;
#endif
    return 0;
}

/* Where the Vulkan pipeline cache is kept. On Android SDL takes a relative path as the app's internal storage,
 * which is where a cache belongs (private, kept over updates, gone with the app's data); elsewhere the slot's
 * user folder. */
static int pipelines_kept; /* the pipeline cache's file was there when the device was made */

static const char *khdays_pipeline_cache_file(void)
{
    /* KHDAYS_PIPELINE_CACHE_FILE=<name>: another file (a new name = a first start, for testing) */
    const char *named = SDL_getenv("KHDAYS_PIPELINE_CACHE_FILE");
    if (named != NULL && named[0] != '\0') {
        return named;
    }
#if defined(__ANDROID__)
    return "pipeline-cache.bin";
#else
    static char path[512];
    if (path[0] == '\0') {
        SDL_snprintf(path, sizeof(path), "%s/pipeline-cache.bin", khdays_host_user_folder());
    }
    return path;
#endif
}

/* The GPU device for `driver` (NULL: any): the port draws with compute shaders and SDL's renderer only,
 * so the Vulkan features SDL asks for by default that a graphics pipeline would use are not required
 * -- ARM's Mali has no clip distances, and refused the device with them. */
static SDL_GPUDevice *make_device(int debug, const char *driver)
{
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_GPUDevice *made;
    if (props == 0) {
        return SDL_CreateGPUDevice(SHADER_FORMATS, debug, driver);
    }
    /* the shaders come in all three (SHADER_FORMATS) */
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug != 0);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    /* KHDAYS_GPU_LOW_POWER=1: the low-power card (a PC's integrated graphics), for measuring there */
    if (SDL_GetHintBoolean("KHDAYS_GPU_LOW_POWER", false)) {
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN, true);
    }
    if (driver != NULL) {
        SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver);
    }
    /* Vulkan: the compiled pipelines kept between starts (third_party/sdl/vulkan-pipeline-cache.patch). Whether
     * the file is there is looked at before the device is made: the device writes it at its first slow compile. */
    SDL_SetHint("SDL_GPU_VULKAN_PIPELINE_CACHE_FILE", khdays_pipeline_cache_file());
    {
        SDL_IOStream *kept = SDL_IOFromFile(khdays_pipeline_cache_file(), "rb");
        pipelines_kept = kept != NULL;
        if (kept != NULL) {
            SDL_CloseIO(kept);
        }
    }
    made = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return made;
}

/* Makes a renderer on a new GPU device. Returns NULL with the reason in `why`. */
static SDL_Renderer *gpu_renderer(char *why, size_t size)
{
    static const char *const names[KHDAYS_BACKEND_COUNT] = {NULL, "direct3d12", "vulkan"};
    const int debug = SDL_getenv("KHDAYS_GPU_DEBUG") != NULL;
    const char *name = video.backend > 0 && video.backend < KHDAYS_BACKEND_COUNT ? names[video.backend] : NULL;
    SDL_GPUDevice *made = NULL;
    SDL_Renderer *r;
    if (name == NULL && SDL_GetHint(SDL_HINT_GPU_DRIVER) == NULL && under_wine()) {
        /* Automatic under Wine: its Direct3D 12 is made of Vulkan (vkd3d), so Vulkan straight away */
        made = make_device(debug, "vulkan");
    }
    device = made != NULL ? made : make_device(debug, name);
    if (device == NULL && name != NULL) {
        /* the graphics API asked for is not available: use the system's (the settings menu says so) */
        char text[480];
        SDL_snprintf(text, sizeof(text), khdays_text(TXT_BACKEND_REFUSED), name, SDL_GetError());
        fprintf(stderr, "host: %s\n", text);
        if (notice != NULL) {
            notice(text);
        }
        device = make_device(debug, NULL);
    }
    if (device == NULL) {
        SDL_snprintf(why, size, "no GPU device: %s", SDL_GetError());
        return NULL;
    }
    window_scale_cap = window_cap_for(device);
    r = SDL_CreateGPURenderer(device, window);
    if (r == NULL) {
        SDL_snprintf(why, size, "no renderer on the %s device: %s", SDL_GetGPUDeviceDriver(device), SDL_GetError());
        SDL_DestroyGPUDevice(device);
        device = NULL;
        return NULL;
    }
    /* One frame in flight: each picture is drawn for the refresh that shows it, so an interpolated 3D is
     * seen where it was placed. */
    if (!SDL_SetGPUAllowedFramesInFlight(device, 1)) {
        fprintf(stderr, "host: the graphics card keeps more than one frame in flight: %s\n", SDL_GetError());
    }
    {
        /* reported at the start, and again when it changes (the Video section, a lost device) */
        static char said[32];
        const char *now = SDL_GetGPUDeviceDriver(device);
        if (!said_backend || SDL_strcmp(said, now) != 0) {
            /* which card and driver (a laptop has two: the session log says which one plays, once it is open) */
            const SDL_PropertiesID props = SDL_GetGPUDeviceProperties(device);
            const char *driver = SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "");
            SDL_snprintf(card_line, sizeof(card_line), "%s on %s (driver %s%s%s)", now,
                         SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_NAME_STRING, "an unnamed card"), driver,
                         driver[0] != '\0' ? " " : "",
                         SDL_GetStringProperty(props, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, "of no version"));
            card_logged = 0;
            fprintf(stderr, "host: the picture goes through the graphics card: %s\n", card_line);
            SDL_strlcpy(said, now, sizeof(said));
            said_backend = 1;
        }
    }
    int first_start_shown = 0;
    if (!pipelines_kept && SDL_strcmp(SDL_GetGPUDeviceDriver(device), "vulkan") == 0) {
        /* the programs below are compiled now, minutes on an older card: say so instead of a black screen */
        fprintf(stderr, "host: no pipeline cache yet: the shaders are compiled (first start)\n");
        khdays_first_start_notice(r);
        first_start_shown = 1;
    }
    raster_ready = khdays_raster3d_open(device);
    if (!raster_ready) {
        fprintf(stderr, "host: no higher internal resolution on this device: %s\n", SDL_GetError());
    }
    if (port2d_wanted()) {
        port2d_ready = khdays_gfx_render_open(device);
        if (port2d_ready && first_start_shown) {
            khdays_gfx_render_make_the_rest(); /* under the same words, not a still picture once the game runs */
        }
        fprintf(stderr,
                port2d_ready ? "host: the 2D is the port's own renderer's\n"
                             : "host: the port's own 2D renderer cannot run here: %s\n",
                SDL_GetError());
    }
    return r;
}

static int make_texture(void)
{
    screens = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, W, 2 * H);
    if (screens == NULL) {
        return 0;
    }
    SDL_SetTextureScaleMode(screens, video.smooth_scaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    SDL_UpdateTexture(screens, NULL, shown, W * 4);
    return 1;
}

/* Makes the renderer and the screens' texture: on the graphics card if it
 * can be used, else with SDL's own renderer (reported once). */
static int make_renderer(void)
{
    char why[320];
    renderer = gpu_renderer(why, sizeof(why));
    if (renderer == NULL) {
        /* no Direct3D 12 or Vulkan: there is no other way to draw */
        char text[640];
        SDL_snprintf(text, sizeof(text), khdays_text(TXT_NEEDS_GRAPHICS_CARD), why);
        fprintf(stderr, "host: %s\n", text);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Kingdom Hearts 358/2 Days (native)", text, window);
        exit(1);
    }
    SDL_SetRenderVSync(renderer, 1);
    vsync_now = 1; /* (khdays_present_wait_for_refresh) */
    layout();
    return make_texture();
}

static void destroy(void)
{
    hd = NULL;
    if (hd_movie != NULL) {
        SDL_DestroyTexture(hd_movie);
        hd_movie = NULL;
    }
    khdays_movie_subtitles_release();
    khdays_text_overlay_close();
    port2d_drawn = 0;
    if (port2d_ready) {
        khdays_gfx_render_close(); /* close it before the renderer and the device */
        port2d_ready = 0;
        one_made = 0;
    }
    if (raster_ready) {
        khdays_raster3d_close(); /* close it before the renderer and the device */
        raster_ready = 0;
    }
    if (screens != NULL) {
        SDL_DestroyTexture(screens);
        screens = NULL;
    }
#if defined(__ANDROID__)
    if (device != NULL) {
        bottom_release();
    }
    page_release();
#endif
    if (renderer != NULL) {
        SDL_DestroyRenderer(renderer);
        renderer = NULL;
    }
    if (device != NULL) {
        SDL_DestroyGPUDevice(device);
        device = NULL;
    }
}

SDL_Renderer *khdays_present_open(SDL_Window *w, KhdaysNotice tell)
{
    window = w;
    notice = tell;
    profile = SDL_getenv("KHDAYS_PROFILE") != NULL;
    shot_dir = SDL_getenv("KHDAYS_SHOTS_HD");
    shots_between = SDL_getenv("KHDAYS_SHOTS_BETWEEN") != NULL;
    SDL_free(shots);
    shots = NULL;
    shot_count = 0;
    if (shot_dir != NULL && SDL_getenv("KHDAYS_SHOTS") != NULL) {
        const char *text = SDL_getenv("KHDAYS_SHOTS");
        while (*text != '\0') {
            char *end;
            const unsigned long frame = SDL_strtoul(text, &end, 10);
            if (end == text) {
                ++text;
                continue;
            }
            Shot *grown = (Shot *)SDL_realloc(shots, (size_t)(shot_count + 1) * sizeof(Shot));
            if (grown == NULL)
                break;
            shots = grown;
            shots[shot_count].frame = (uint32_t)frame;
            shots[shot_count].after = 0;
            shots[shot_count++].taken = 0;
            text = end;
        }
        SDL_CreateDirectory(shot_dir);
    }
    if (!make_renderer()) {
        destroy();
        return NULL;
    }
    return renderer;
}

void khdays_present_close(void)
{
    destroy();
    window = NULL;
}

int khdays_present_gpu(void)
{
    return device != NULL;
}

/* Two screens side by side ([video] two_screens): each the DS's width, whatever the aspect. */
static int side_by_side(void)
{
#if defined(__ANDROID__)
    if (two_displays) {
        return 0; /* each screen on its own display */
    }
#endif
    return !video.one_screen && video.two_screens == KHDAYS_TWO_SIDE_BY_SIDE;
}

/* The width of engine A's screen for the aspect setting, in DS pixels: 256 at 4:3; 342 at 16:9 and 308
 * at 16:10 (rounded up to even, so the DS's 256 columns sit whole in the middle); for "window", as wide
 * as the window at the screens' height, up to three times the DS's. */
static int columns_now(void)
{
    int pw = 0, ph = 0, n;
    if (device == NULL || !raster_ready || side_by_side()) {
        return W;
    }
    switch (video.aspect) {
    case KHDAYS_ASPECT_16_9: return 342;
    case KHDAYS_ASPECT_16_10: return 308;
    case KHDAYS_ASPECT_WINDOW:
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        /* the window's width at the picture's height: 384 lines for two screens in it, 192 for one or a display of its own */
#if defined(__ANDROID__)
        n = ph > 0 ? (int)((double)pw * (video.one_screen || two_displays ? H : 2 * H) / ph) & ~1 : W;
#else
        n = ph > 0 ? (int)((double)pw * (video.one_screen ? H : 2 * H) / ph) & ~1 : W;
#endif
        return n < W ? W : n > 3 * W ? 3 * W : n;
    default: return W;
    }
}

/* The window's pixels a DS pixel the picture is shown at: the presentation
 * (the picture's columns, one screen's rows or two) fitted into the window. */
static float shown_scale(void)
{
    int pw = 0, ph = 0;
    const KhdaysTwoScreensLayout two = khdays_two_screens_layout(side_by_side(), columns_now(), W, W);
    const int across = video.one_screen ? columns_now() : two.width, rows = video.one_screen ? H : two.height;
    float sx, sy;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    sx = (float)pw / (float)across;
    sy = (float)ph / (float)rows;
    return sx < sy ? sx : sy;
}

/* Auto (auto_quality.h): with a screen on auto, the pair measured for the screen mode shown (one screen [0], two
 * [1]), or while a test runs its candidate. 0: none (auto as before: the window's). */
static int auto_test_upper, auto_test_lower;
static int auto_upper_now(void);
static int auto_lower_now(void);

/* The internal resolution now: the setting, or for "window" the window's own size (smooth scaling:
 * the whole multiple at least as large, shrunk on the card; sharp: the largest that fits with square
 * DS pixels). If the card could not make a scale (refused_scale) the next one down is used. */
static int scale_now(void)
{
    int n = video.internal_resolution;
    if (n == KHDAYS_RESOLUTION_WINDOW && auto_upper_now() > 0) {
        n = auto_upper_now();
    } else if (n == KHDAYS_RESOLUTION_WINDOW) {
        const float s = shown_scale();
        n = video.smooth_scaling ? (int)SDL_ceilf(s - 0.01f) : (int)SDL_floorf(s);
        n = n < 1 ? 1 : n;
        if (window_scale_cap > 0 && n > window_scale_cap) {
            n = window_scale_cap; /* an older handheld's graphics card (window_cap_for) */
        }
    }
    if (refused_scale > 1 && n >= refused_scale) {
        n = refused_scale - 1;
    }
    return n;
}

/* Auto's 2D scale (both engines', as before the two settings): the window's own (smooth scaling: the whole multiple
 * at least as large, shrunk on the card; sharp: the largest that fits), so the HUD, menus and text stay as sharp as
 * the window whatever the internal resolution. It follows the window's layout, so it changes with one screen or two;
 * a number chosen in the settings does not. */
static int auto_scale2d(void)
{
    const float s = shown_scale();
    int n;
    n = video.smooth_scaling ? (int)SDL_ceilf(s - 0.01f) : (int)SDL_floorf(s);
    {
        /* a tablet's screen is 9 to 12 times the DS's: the 2D composed at that costs the card 100 ms and more a
         * picture, so on one Android display it stops at android_2d_cap and is stretched the rest of the way.
         * Two displays (the Thor's) keep the window's: 59.8 fps there at 2x. KHDAYS_2D_CAP sets another, for
         * measuring, and on a PC for seeing what such a device shows */
        static int asked = -1;
        int cap;
        if (asked < 0) {
            const char *e = SDL_getenv("KHDAYS_2D_CAP");
            asked = e != NULL && SDL_atoi(e) > 0 ? SDL_atoi(e) : 0;
        }
#if defined(__ANDROID__)
        cap = asked > 0 ? asked : two_displays ? 0 : android_2d_cap;
#else
        cap = asked;
#endif
        n = cap > 0 && n > cap ? cap : n;
    }
    return n < 1 ? 1 : n;
}

/* Engine `engine`'s 2D scale over a 3D at `n3d`: engine A's (the upper screen's) is the 3D's, the upper screen
 * being one setting ([video] internal_resolution); engine B's [video] lower_resolution as chosen, or auto
 * (auto_scale2d, never below the 3D's, as before). The 2D check (KHDAYS_GFX=check) compares at the 3D's. */
static int scale2d_for(int engine, int n3d)
{
    if (port2d_mode == 2 || engine == 0) {
        return n3d < 1 ? 1 : n3d;
    }
    const int setting = video.lower_resolution;
    if (setting == KHDAYS_RESOLUTION_WINDOW && auto_lower_now() > 0) {
        return auto_lower_now();
    }
    return khdays_two_screens_scale2d(setting, auto_scale2d(), setting == KHDAYS_RESOLUTION_WINDOW ? n3d : 1);
}

/* The finer of the two engines' 2D scales: the HD pieces' images are made at it, each screen then reading them at
 * its own. */
static int scale2d_finer(int n3d)
{
    return SDL_max(scale2d_for(0, n3d), scale2d_for(1, n3d));
}

/* ---- Auto: the pair measured where the player plays (auto_quality.h) ---------------------------------------
 * With a screen on auto, the first time the player is in the field in a screen mode with no pair measured for it
 * (or after a screen was set to auto again, or on another graphics card) the candidates are tried in turn while the
 * game goes on: each applied (the game fills its next packages at it), let settle, its pictures counted. The best
 * that holds KHDAYS_AUTO_TARGET is kept for that mode and written to the settings file by the window. Anything but
 * play in the field (a menu, a scene, a person's words, the pause, the settings) stops it; it starts again later.
 * Then a watch over play: under KHDAYS_AUTO_FLOOR for some seconds owes a step down, taken between missions. */
#define AUTO_STABLE_MS 1500    /* in the field this long before a test starts */
#define AUTO_SETTLE_MS 700     /* after a candidate is applied, before its pictures count */
#define AUTO_SETTLE_PICTURES 15
#define AUTO_MEASURE_MS 1500
#define AUTO_LIMIT_MS 30000    /* a test's most */
#define AUTO_RETRY_MS 10000    /* after a test stopped */
#define AUTO_NOTICE_SIZE 240

enum { AUTO_IDLE, AUTO_SETTLING, AUTO_MEASURING };
static int auto_state, auto_test_mode;
static KhdaysAutoSearch auto_search;
static Uint64 auto_began, auto_phase_at, auto_field_since, auto_retry_at;
static unsigned auto_pictures;
static KhdaysAutoWatch auto_watch[2]; /* each screen mode's */
static int auto_watched_mode = -1;     /* the mode the watch's seconds were counted in */
static Uint64 auto_watch_since;
static unsigned auto_watch_pictures;
static SDL_AtomicInt auto_mission = {-1};              /* the last package's situation.mission (-1 none) */
static int auto_save_pending;                   /* khdays_present_take_auto */
static char auto_notice[AUTO_NOTICE_SIZE];       /* khdays_present_take_notice */
static int auto_notice_pending;

/* Whether Auto has anything to do: on Android, the port's 2D drawing and a screen on auto. A PC keeps the window's
 * own size for auto, as before: its player sets a resolution by hand, and no pair is measured or used there. */
static int auto_on(void)
{
#if !defined(__ANDROID__)
    return 0;
#else
    return device != NULL && port2d_ready && port2d_mode == 1 &&
           (video.internal_resolution == KHDAYS_RESOLUTION_WINDOW || video.lower_resolution == KHDAYS_RESOLUTION_WINDOW);
#endif
}

static int auto_mode(void)
{
    return video.one_screen ? 0 : 1;
}

/* The graphics card's key for its pairs: card_line as the settings file keeps it ('#' starts a comment there). */
static void auto_card_key(char *key, size_t size)
{
    SDL_strlcpy(key, card_line, size);
    for (char *c = key; *c != '\0'; ++c) {
        if (*c == '#') {
            *c = '_';
        }
    }
}

/* The mode's measured pair, on this graphics card. */
static int auto_have(int mode)
{
#if !defined(__ANDROID__)
    (void)mode;
    (void)auto_card_key;
    return 0; /* (auto_on: none on a PC, whatever a settings file brought along says) */
#else
    char key[KHDAYS_AUTO_CARD_SIZE];
    if (video.auto_upper[mode] <= 0 || video.auto_lower[mode] <= 0 || card_line[0] == '\0') {
        return 0;
    }
    auto_card_key(key, sizeof(key));
    return SDL_strcmp(video.auto_card, key) == 0;
#endif
}

static int auto_upper_now(void)
{
    if (auto_test_upper > 0) {
        return auto_test_upper;
    }
    return auto_have(auto_mode()) ? video.auto_upper[auto_mode()] : 0;
}

static int auto_lower_now(void)
{
    if (auto_test_lower > 0) {
        return auto_test_lower;
    }
    return auto_have(auto_mode()) ? video.auto_lower[auto_mode()] : 0;
}

/* The player plays in the field: no event's scene or words, the HUD up, no pause, menu or HD movie. */
static int auto_field_ok(void)
{
    const unsigned states = khdays_onescreen_states();
    const unsigned busy = (1u << KHDAYS_ST_EVENT) | (1u << KHDAYS_ST_SCENE) | (1u << KHDAYS_ST_DIALOG);
    return khdays_onescreen_scene() == KHDAYS_SIT_FIELD && (states & busy) == 0u &&
           (states & (1u << KHDAYS_ST_HUD)) != 0u && !khdays_onescreen_paused() && !khdays_movie_hd_showing() &&
           !khdays_settings_is_open();
}

static int auto_round(float s)
{
    const int n = video.smooth_scaling ? (int)SDL_ceilf(s - 0.01f) : (int)SDL_floorf(s);
    return n < 1 ? 1 : n;
}

/* The most the upper screen's display fits: the picture's own scale (one screen, or two in one window); with the
 * lower screen on a display of its own, the upper display alone. */
static int auto_upper_max(void)
{
    float s = shown_scale();
#if defined(__ANDROID__)
    if (two_displays && !video.one_screen) {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        const float sx = (float)pw / (float)columns_now(), sy = (float)ph / (float)H;
        s = sx < sy ? sx : sy;
    }
#endif
    int n = auto_round(s);
    if (window_scale_cap > 0 && n > window_scale_cap) {
        n = window_scale_cap; /* an older handheld's card (window_cap_for) */
    }
    if (refused_scale > 1 && n >= refused_scale) {
        n = refused_scale - 1;
    }
    return n;
}

/* The most for the lower screen: its own display's fit, else (one picture) the upper's. */
static int auto_lower_max(int upper_max)
{
#if defined(__ANDROID__)
    int w = 0, h = 0;
    if (two_displays && !video.one_screen && khdays_bottom_fit_size(&w, &h) && w > 0 && h > 0) {
        const float sx = (float)w / (float)W, sy = (float)h / (float)H;
        return auto_round(sx < sy ? sx : sy);
    }
#endif
    return upper_max;
}

/* The pictures a second asked of a pair: KHDAYS_AUTO_TARGET, or with a display that shows fewer (VSync: its
 * refresh; the DS picture: the game's 60) a little under what it shows -- no headroom left to measure there. */
static int auto_target(void)
{
    float shows = 0.0f;
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    if (mode != NULL && mode->refresh_rate > 0.0f) {
        shows = mode->refresh_rate;
    }
    if (video.picture_ds && (shows <= 0.0f || shows > 60.0f)) {
        shows = 60.0f;
    }
    if (shows > 0.0f && (int)shows - 3 < KHDAYS_AUTO_TARGET) {
        return (int)shows - 3;
    }
    return KHDAYS_AUTO_TARGET;
}

/* The watch's floor: KHDAYS_AUTO_FLOOR, or under what a slower display shows (as auto_target). */
static int auto_floor(void)
{
    const int target = auto_target();
    return target - 3 < KHDAYS_AUTO_FLOOR && target < KHDAYS_AUTO_TARGET ? target - 3 : KHDAYS_AUTO_FLOOR;
}

static void auto_say(const char *text)
{
    SDL_strlcpy(auto_notice, text, sizeof(auto_notice));
    auto_notice_pending = 1;
}

static void auto_apply(Uint64 now)
{
    auto_test_upper = auto_search.setup.upper_auto ? auto_search.upper : 0;
    auto_test_lower = auto_search.setup.lower_auto ? auto_search.lower : 0;
    auto_state = AUTO_SETTLING;
    auto_phase_at = now;
    auto_pictures = 0;
}

static void auto_stop(Uint64 now, const char *why)
{
    auto_test_upper = auto_test_lower = 0;
    auto_state = AUTO_IDLE;
    auto_retry_at = now + AUTO_RETRY_MS;
    fprintf(stderr, "host: auto: the test stopped (%s); tried again later\n", why);
    khdays_log("graphics: auto: the test stopped (%s); tried again later", why);
}

static void auto_begin(Uint64 now, int mode)
{
    KhdaysAutoSetup setup;
    setup.upper_auto = video.internal_resolution == KHDAYS_RESOLUTION_WINDOW;
    setup.lower_auto = video.lower_resolution == KHDAYS_RESOLUTION_WINDOW;
    setup.upper_max = auto_upper_max();
    setup.lower_max = auto_lower_max(setup.upper_max);
    setup.upper_fixed = setup.upper_auto ? setup.upper_max : scale_now();
    setup.lower_fixed = setup.lower_auto ? KHDAYS_AUTO_SCALE_MIN : video.lower_resolution;
    setup.target = auto_target();
    khdays_auto_search_start(&auto_search, &setup);
    auto_test_mode = mode;
    auto_began = now;
    auto_apply(now);
    fprintf(stderr, "host: auto: testing %s (upper to %dx, lower to %dx) for %d pictures a second\n",
            mode == 0 ? "one screen" : "two screens", setup.upper_max, setup.lower_max, setup.target);
    khdays_log("graphics: auto: testing %s (upper to %dx, lower to %dx) for %d pictures a second",
               mode == 0 ? "one screen" : "two screens", setup.upper_max, setup.lower_max, setup.target);
    {
        char text[AUTO_NOTICE_SIZE];
        SDL_snprintf(text, sizeof(text), khdays_text(TXT_AUTO_TESTING), setup.target);
        auto_say(text);
    }
}

/* A pair to keep for `mode`: the window writes it to the settings file. */
static void auto_keep(int mode, int upper, int lower, int fps)
{
    video.auto_upper[mode] = upper;
    video.auto_lower[mode] = lower;
    video.auto_fps[mode] = fps;
    char key[KHDAYS_AUTO_CARD_SIZE];
    auto_card_key(key, sizeof(key));
    if (SDL_strcmp(video.auto_card, key) != 0) {
        /* another card's pairs are not this one's */
        video.auto_upper[!mode] = video.auto_lower[!mode] = video.auto_fps[!mode] = 0;
        SDL_strlcpy(video.auto_card, key, sizeof(video.auto_card));
    }
    auto_save_pending = 1;
}

static void auto_done(void)
{
    const int mode = auto_test_mode;
    khdays_auto_search_finish(&auto_search);
    auto_test_upper = auto_test_lower = 0;
    auto_state = AUTO_IDLE;
    auto_keep(mode, auto_search.best_upper, auto_search.best_lower, auto_search.best_fps);
    SDL_zero(auto_watch[mode]);
    auto_watch_since = 0;
    fprintf(stderr, "host: auto: %s kept upper %dx, lower %dx (%d pictures a second)\n",
            mode == 0 ? "one screen" : "two screens", auto_search.best_upper, auto_search.best_lower,
            auto_search.best_fps);
    khdays_log("graphics: auto: %s kept upper %dx, lower %dx (%d pictures a second)",
               mode == 0 ? "one screen" : "two screens", auto_search.best_upper, auto_search.best_lower,
               auto_search.best_fps);
    {
        char text[AUTO_NOTICE_SIZE];
        SDL_snprintf(text, sizeof(text), khdays_text(TXT_AUTO_SET), auto_search.setup.target, auto_search.best_upper,
                     auto_search.best_lower, auto_search.best_fps);
        auto_say(text);
    }
}

/* The watch over play, with a pair in force: a second's pictures at a time in the field; a step owed is taken
 * between missions (the Grey Area: no mission). */
static void auto_watch_tick(Uint64 now, int playing, int mode)
{
    if (!auto_have(mode)) {
        return;
    }
    if (!playing || mode != auto_watched_mode) {
        /* the second in progress is left out, and the seconds in a row before it (another mode's too) */
        auto_watch_since = 0;
        auto_watch[0].low_seconds = auto_watch[1].low_seconds = 0;
        auto_watched_mode = playing ? mode : -1;
        if (!playing) {
            return;
        }
    }
    if (auto_watch_since == 0) {
        auto_watch_since = now;
        auto_watch_pictures = 0;
    }
    ++auto_watch_pictures;
    if (now - auto_watch_since >= 1000u) {
        const int pictures = (int)(auto_watch_pictures * 1000.0 / (double)(now - auto_watch_since) + 0.5);
        khdays_auto_watch_second(&auto_watch[mode], pictures, auto_floor());
        auto_watch_since = now;
        auto_watch_pictures = 0;
    }
    if (auto_watch[mode].owed && SDL_GetAtomicInt(&auto_mission) == 0) {
        int upper = video.auto_upper[mode], lower = video.auto_lower[mode];
        auto_watch[mode].owed = 0;
        if (khdays_auto_step_down(video.internal_resolution == KHDAYS_RESOLUTION_WINDOW,
                                  video.lower_resolution == KHDAYS_RESOLUTION_WINDOW, &upper, &lower)) {
            char text[AUTO_NOTICE_SIZE];
            auto_keep(mode, upper, lower, 0);
            fprintf(stderr, "host: auto: play fell under %d pictures a second; %s now upper %dx, lower %dx\n",
                    KHDAYS_AUTO_FLOOR, mode == 0 ? "one screen" : "two screens", upper, lower);
            khdays_log("graphics: auto: play fell under %d pictures a second; %s now upper %dx, lower %dx",
                       KHDAYS_AUTO_FLOOR, mode == 0 ? "one screen" : "two screens", upper, lower);
            SDL_snprintf(text, sizeof(text), khdays_text(TXT_AUTO_STEPPED), KHDAYS_AUTO_FLOOR, upper, lower);
            auto_say(text);
        }
    }
}

/* Once a picture drawn (khdays_present_draw). */
static void auto_tick(void)
{
    const Uint64 now = SDL_GetTicks();
    const int playing = auto_on() && auto_field_ok();
    const int mode = auto_mode();
    if (!playing) {
        auto_field_since = 0;
    } else if (auto_field_since == 0) {
        auto_field_since = now;
    }
    if (auto_state == AUTO_IDLE) {
        if (playing && !auto_have(mode) && now >= auto_retry_at && now - auto_field_since >= AUTO_STABLE_MS) {
            auto_begin(now, mode);
        } else if (auto_on()) {
            auto_watch_tick(now, playing, mode);
        }
        return;
    }
    if (!playing || mode != auto_test_mode) {
        auto_stop(now, playing ? "the screens changed" : "no longer playing in the field");
        return;
    }
    if (now - auto_began >= AUTO_LIMIT_MS) {
        auto_done(); /* the best so far */
        return;
    }
    ++auto_pictures;
    if (auto_state == AUTO_SETTLING) {
        if (now - auto_phase_at >= AUTO_SETTLE_MS && auto_pictures >= AUTO_SETTLE_PICTURES) {
            auto_state = AUTO_MEASURING;
            auto_phase_at = now;
            auto_pictures = 0;
        }
    } else if (now - auto_phase_at >= AUTO_MEASURE_MS) {
        const int fps = (int)(auto_pictures * 1000.0 / (double)(now - auto_phase_at) + 0.5);
        fprintf(stderr, "host: auto: upper %dx, lower %dx: %d pictures a second\n", auto_search.upper,
                auto_search.lower, fps);
        khdays_log("graphics: auto: upper %dx, lower %dx: %d pictures a second", auto_search.upper, auto_search.lower,
                   fps);
        if (khdays_auto_search_measured(&auto_search, fps)) {
            auto_apply(now);
        } else {
            auto_done();
        }
    }
}

int khdays_present_take_auto(KhdaysVideo *into)
{
    if (!auto_save_pending) {
        return 0;
    }
    auto_save_pending = 0;
    SDL_memcpy(into->auto_upper, video.auto_upper, sizeof(video.auto_upper));
    SDL_memcpy(into->auto_lower, video.auto_lower, sizeof(video.auto_lower));
    SDL_memcpy(into->auto_fps, video.auto_fps, sizeof(video.auto_fps));
    SDL_strlcpy(into->auto_card, video.auto_card, sizeof(into->auto_card));
    return 1;
}

int khdays_present_auto_testing(void)
{
    return auto_state != AUTO_IDLE;
}

int khdays_present_take_notice(char *text, int size)
{
    if (!auto_notice_pending) {
        return 0;
    }
    auto_notice_pending = 0;
    SDL_strlcpy(text, auto_notice, (size_t)size);
    return 1;
}

/* Whether engine A's 3D is drawn on the graphics card: at an internal
 * resolution above 1, or wider than the DS's. */
static int drawing_3d(void)
{
    /* (on one screen: always, with its 3D as wide as the picture) */
    return device != NULL && raster_ready && (scale_now() > 1 || columns_now() > W || video.one_screen);
}

int khdays_present_wants(void)
{
    /* not at a scale the device refused: then the 1x picture is shown */
    int wants = drawing_3d() && scale_now() != refused_scale ? KHDAYS_WANT_3D | KHDAYS_WANT_COMPOSITION : 0;
    if (port2d_ready) {
        /* the 3D for engine A's screen; the 2D engines' records only for checking against the old way */
        wants = KHDAYS_WANT_2D | KHDAYS_WANT_3D | (port2d_mode == 2 ? wants : 0);
    }
    if (video.one_screen) {
        wants |= KHDAYS_WANT_SITUATION; /* what the one-screen picture needs to tell the situation */
    }
    if (auto_on()) {
        wants |= KHDAYS_WANT_SITUATION; /* Auto tests and watches only in the field */
    }
#if defined(__ANDROID__)
    if (two_displays) {
        wants |= KHDAYS_WANT_SITUATION; /* whether the title shows (title_one) */
    }
    if (!port2d_ready) {
        wants |= KHDAYS_WANT_SITUATION; /* the touch controls' situation, in every layout (present_now) */
    }
#endif
    return wants;
}

int khdays_present_columns(void)
{
    return drawing_3d() ? columns_now() : W;
}

int khdays_present_scale(void)
{
    return port2d_ready && device != NULL ? scale2d_finer(scale_now()) : 1;
}

int khdays_present_text_scale(void)
{
    /* only while the one-screen picture is what shows: nothing else draws the overlay's elements */
    if (!port2d_ready || device == NULL || !video.one_screen || !one_drawn) {
        return 0;
    }
    /* the upper screen's scale decides (the text kept sharp when it is drawn coarser than shown), not the lower's */
    return khdays_text_overlay_scale(scale2d_for(0, scale_now()), shown_scale(), khdays_onescreen_scene(),
                                     khdays_onescreen_states());
}

/* Lays out the picture for its width now: the two screens one above the other or side by side
 * (two_screens.h), the DS's 256 columns of each, fitted to the window. */
static void present_size(int w, int h);

static void layout(void)
{
    const KhdaysTwoScreensLayout two = khdays_two_screens_layout(side_by_side(), khdays_present_columns(), W, W);
    columns = khdays_present_columns();
    /* one screen: each frame sets what it shows (khdays_present_draw); until then, leave it */
    presented_w = presented_h = 0;
    present_size(video.one_screen ? columns : two.width, video.one_screen ? H : two.height);
}

void khdays_present_resized(void)
{
    layout();
}

/* Saves one screen as a PNG; `pixels` are 0x00RRGGBB. */
static void save_png(uint32_t frame, const char *which, const uint32_t *pixels, int w, int h)
{
    char path[512];
    uint8_t *rgba = (uint8_t *)SDL_malloc((size_t)w * (size_t)h * 4);
    const char *error;
    if (rgba == NULL) {
        return;
    }
    for (int i = 0; i < w * h; ++i) {
        rgba[4 * i] = (uint8_t)(pixels[i] >> 16);
        rgba[4 * i + 1] = (uint8_t)(pixels[i] >> 8);
        rgba[4 * i + 2] = (uint8_t)pixels[i];
        rgba[4 * i + 3] = 255;
    }
    SDL_snprintf(path, sizeof(path), "%s/frame_%05u_%s.png", shot_dir, frame, which);
    error = khdays_png_write(path, rgba, w, h);
    if (error != NULL) {
        fprintf(stderr, "host: cannot write %s: %s\n", path, error);
    } else {
        fprintf(stderr, "host: frame saved to %s (%dx%d)\n", path, w, h);
    }
    SDL_free(rgba);
}

/* The texture and width in DS columns a screen shows: engine `engine`'s
 * picture, or for engine B the capture of engine A's kept (the 3D on both
 * screens, gfx_render.c). */
static SDL_Texture *screen_texture(int engine, int *width)
{
    SDL_Texture *captured = engine == 1 ? khdays_gfx_render_captured(renderer, width) : NULL;
    if (captured != NULL) {
        return captured;
    }
    *width = khdays_gfx_render_columns(engine);
    return khdays_gfx_render_texture(renderer, engine);
}

/* The part of a screen's texture, `width` DS columns wide, that holds the
 * DS's own 256 columns: all of it, or the middle of engine A drawn wider. */
static SDL_FRect ds_columns(SDL_Texture *texture, int width)
{
    float pw = 0.0f, ph = 0.0f;
    SDL_FRect part;
    SDL_GetTextureSize(texture, &pw, &ph);
    if (width <= W) {
        part.x = 0.0f;
        part.w = pw;
    } else {
        const float per_column = pw / (float)width;
        part.x = (float)(width - W) / 2.0f * per_column;
        part.w = (float)W * per_column;
    }
    part.y = 0.0f;
    part.h = ph;
    return part;
}

/* KHDAYS_GFX=savings: the one-screen picture just drawn (`one`), or both screens (NULL), drawn again whole, in one
 * piece, with nothing kept and every texel composed (khdays_gfx_render_set_reference): what [video] partial_2d and
 * keep_screens leave out, and what the 2D composed a DS dot at a time gives, must not show. Each picture that
 * differs is said, and the count every 600. The second picture is the one shown, and the screens it composed whole
 * are what a later picture keeps: a screen wrongly kept is caught where it first shows. What moves between the two
 * draws differs by itself (a list's rows sliding in, the map's marker): a run with both settings off says those too,
 * and only what the run with them on says more is theirs. */
static void check_savings(const KhdaysFramePackage *p, int scale, int scale_b, int scale3d, int raster,
                          const KhdaysOneScreenDraw *one)
{
    static int asked = -1, pictures, differing;
    const int count_of = one != NULL ? 1 : 2; /* the pictures compared: the one-screen picture, or engine A's and B's */
    int w[2] = {0, 0}, h[2] = {0, 0}, rw[2] = {0, 0}, rh[2] = {0, 0}, drawn, differs = 0;
    uint32_t *fast[2] = {NULL, NULL}, *whole[2] = {NULL, NULL};
    if (asked < 0) {
        const char *gfx = SDL_getenv("KHDAYS_GFX");
        asked = gfx != NULL && SDL_strcmp(gfx, "savings") == 0;
    }
    if (!asked || p->capture || (one != NULL && khdays_gfx_render_drew_quads())) {
        /* (a display capture's bank is not taken the same way twice: gfx_render.c plan_capture; a picture drawn as
         * quads is not made at the same size: tests/gpu_pieces_test.c compares those) */
        return;
    }
    for (int k = 0; k < count_of; ++k) {
        fast[k] = khdays_gfx_render_read(one != NULL ? 2 : k, &w[k], &h[k]);
    }
    khdays_gfx_render_set_reference(1);
    drawn = one != NULL ? khdays_gfx_render_draw_one(p, scale, scale_b, scale3d, raster, one)
                        : khdays_gfx_render_draw(p, scale, scale_b, scale3d, raster);
    for (int k = 0; drawn && k < count_of; ++k) {
        whole[k] = khdays_gfx_render_read(one != NULL ? 2 : k, &rw[k], &rh[k]);
    }
    khdays_gfx_render_set_reference(0);
    for (int k = 0; k < count_of; ++k) {
        if (fast[k] != NULL && whole[k] != NULL && w[k] == rw[k] && h[k] == rh[k]) {
            int x0 = w[k], y0 = h[k], x1 = -1, y1 = -1;
            long count = 0;
            for (int y = 0; y < h[k]; ++y) {
                for (int x = 0; x < w[k]; ++x) {
                    const size_t at = (size_t)y * (size_t)w[k] + (size_t)x;
                    if (fast[k][at] != whole[k][at]) {
                        ++count;
                        x0 = x < x0 ? x : x0;
                        y0 = y < y0 ? y : y0;
                        x1 = x > x1 ? x : x1;
                        y1 = y > y1 ? y : y1;
                    }
                }
            }
            if (count > 0) {
                differs = 1;
                fprintf(stderr, "savings check: frame %u differs in %ld texels of %dx%d%s, within %d,%d to %d,%d\n",
                        p->frame, count, w[k], h[k], one != NULL ? "" : k == 0 ? " (engine A)" : " (engine B)", x0, y0,
                        x1, y1);
            }
        } else {
            fprintf(stderr, "savings check: frame %u could not be drawn or read twice\n", p->frame);
        }
        SDL_free(fast[k]);
        SDL_free(whole[k]);
    }
    differing += differs;
    if (++pictures % 600 == 0) {
        fprintf(stderr, "savings check: %d pictures, %d differed\n", pictures, differing);
    }
}

/* KHDAYS_SHOTS_HD: the screens of this frame, as presented, for each shot asked at it or before it not yet taken
 * (`first`: the frame's first picture); with KHDAYS_SHOTS_BETWEEN, the one-screen picture drawn again between it and
 * the next game frame too. */
static void save_shots(const KhdaysFramePackage *p, int first)
{
    for (int n = 0; one_drawn && n < shot_count; ++n) {
        int w = 0, h = 0;
        uint32_t *pixels = shots[n].after > 0 ? khdays_gfx_render_read(2, &w, &h) : NULL;
        if (pixels != NULL) {
            char which[48];
            SDL_snprintf(which, sizeof(which), "one_%02d_a%03d", 6 - shots[n].after,
                         (int)SDL_lround(picture_alpha * 1000.0));
            save_png(shots[n].frame, which, pixels, w, h);
            SDL_free(pixels);
            --shots[n].after;
        }
    }
    if (!first) {
        return;
    }
    for (int n = 0; n < shot_count; ++n) {
        if (shots[n].taken || shots[n].frame > p->frame)
            continue;
        shots[n].taken = 1;
        shots[n].after = shots_between ? 5 : 0;
        if (one_drawn) {
            /* the one-screen picture */
            int w = 0, h = 0;
            uint32_t *pixels = khdays_gfx_render_read(2, &w, &h);
            if (pixels != NULL) {
                save_png(p->frame, "one", pixels, w, h);
                SDL_free(pixels);
            }
        } else if (port2d_drawn) {
            /* the port's own screens, as they are presented */
            for (int e = 0; e < 2; ++e) {
                int w = 0, h = 0;
                uint32_t *pixels = khdays_gfx_render_read(e == 1 && khdays_gfx_render_captured_shown() ? 3 : e, &w, &h);
                if (pixels != NULL) {
                    save_png(p->frame, (e == 0) == (p->upper == 0) ? "upper" : "lower", pixels, w, h);
                    SDL_free(pixels);
                }
            }
        } else {
            int w = 0, h = 0;
            uint32_t *a = hd != NULL ? khdays_raster3d_read(&w, &h) : NULL;
            const char *engine_a = p->upper == 0 ? "upper" : "lower";
            if (a != NULL) {
                save_png(p->frame, engine_a, a, w, h);
                SDL_free(a);
            } else {
                save_png(p->frame, engine_a, p->screens[0], W, H);
            }
            save_png(p->frame, p->upper == 0 ? "lower" : "upper", p->screens[1], W, H);
        }
    }
}

/* KHDAYS_PROFILE: counts one frame drawn; `hd_ms` is how long its 3D at N x took (negative: none). */
static void count_frame(const KhdaysFramePackage *p, double hd_ms)
{
    if (last_frame != 0 && p->frame > last_frame + 1 + p->alike) {
        stats.not_drawn += (int)(p->frame - last_frame - 1 - p->alike); /* not counting frames that showed the same */
    }
    last_frame = p->frame;
    if (hd_ms >= 0) {
        stats.hd_frames++;
        stats.hd_ms += hd_ms;
        stats.hd_max_ms = hd_ms > stats.hd_max_ms ? hd_ms : stats.hd_max_ms;
    }
    if (++stats.frames == 300) {
        fprintf(stderr,
                "host: 300 frames drawn, %d frames the game showed not drawn; %d at internal resolution %d, "
                "prepared in %.2f ms on average, %.2f at most\n",
                stats.not_drawn, stats.hd_frames, scale_now(), stats.hd_frames ? stats.hd_ms / stats.hd_frames : 0.0,
                stats.hd_max_ms);
        SDL_zero(stats);
    }
}

/* KHDAYS_GFX=check at N x: compares engine A as the port composed it with the
 * same 3D composed the old way (gpu_raster3d.c's records). */
static void port2d_compare_hd(const KhdaysFramePackage *p, int scale)
{
    int w = 0, h = 0, w2 = 0, h2 = 0;
    uint32_t *mine = khdays_gfx_render_read(0, &w, &h), *old = NULL;
    unsigned long long differing = 0;
    khdays_raster3d_set_fine(0);
    if (mine != NULL && khdays_raster3d_draw(p, scale, video.texture_smoothing)) {
        old = khdays_raster3d_read(&w2, &h2);
    }
    if (mine != NULL && old != NULL && w == w2 && h == h2) {
        for (int i = 0; i < w * h; ++i) {
            differing += (mine[i] & 0xffffff) != (old[i] & 0xffffff);
        }
        if (differing != 0 && port2d_check.pixels == 0) {
            fprintf(stderr,
                    "host: the port's 2D at %dx: frame %u, engine A differs from the old composition in %llu "
                    "pixels\n",
                    scale, p->frame, differing);
            if (SDL_getenv("KHDAYS_SHOT_DIR") != NULL) {
                /* save both pictures, to look at */
                const char *saved = shot_dir;
                shot_dir = SDL_getenv("KHDAYS_SHOT_DIR");
                save_png(p->frame, "gfxcheck_port", mine, w, h);
                save_png(p->frame, "gfxcheck_old", old, w, h);
                shot_dir = saved;
            }
        }
        port2d_check.pixels += differing;
    }
    SDL_free(mine);
    SDL_free(old);
    if (++port2d_check.frames == 300) {
        fprintf(stderr, "host: the port's 2D at %dx against the old composition: %llu pixels differed in 300 frames\n",
                scale, port2d_check.pixels);
        port2d_check.frames = 0;
        port2d_check.pixels = 0;
    }
}

/* KHDAYS_GFX=check: reads the port's screens back and compares them with the 2D engines'. */
static void port2d_compare(const KhdaysFramePackage *p)
{
    for (int e = 0; e < 2; ++e) {
        int w = 0, h = 0;
        uint32_t *mine = khdays_gfx_render_read(e, &w, &h);
        unsigned long long differing = 0;
        if (mine == NULL || w != W || h != H) {
            SDL_free(mine);
            continue;
        }
        for (int i = 0; i < W * H; ++i) {
            differing += (mine[i] & 0xffffff) != (p->screens[e][i] & 0xffffff);
        }
        if (differing != 0 && port2d_check.pixels == 0) {
            fprintf(stderr, "host: the port's 2D: frame %u, engine %c differs in %llu pixels\n", p->frame,
                    e ? 'B' : 'A', differing);
        }
        port2d_check.pixels += differing;
        SDL_free(mine);
    }
    if (++port2d_check.frames == 300) {
        fprintf(stderr, "host: the port's 2D against the 2D engines: %llu pixels differed in 300 frames\n",
                port2d_check.pixels);
        port2d_check.frames = 0;
        port2d_check.pixels = 0;
    }
}

/* --- The 3D at the monitor's refresh rate ---------------- */

/* The 3D lists of the latest game frames since a cut, up to three (the oldest first), when the game made each (its
 * clock) and the screen each is on. A picture shows the game's time a steady while ago (`picture_delay`): a game
 * frame and the longest the latest lists took to reach the window, so the next list is there before the picture
 * reaches the newest -- placed between the two lists about that time. Placed from each list's arrival instead, it
 * stood still for a refresh whenever a list reached the window later than the one before: a display not a multiple
 * of the game's 30 pictures a second (144, 165 Hz) takes them 5 and 6 refreshes apart, so the camera stuttered some
 * three times a second (seen 2026-11-06 at 165 Hz: 427 times in 157 s of play, none since; the picture 6.5 ms
 * later). */
#define KEPT_LISTS 3
static KhdaysG3dList logic_list[KEPT_LISTS];
static uint64_t logic_time[KEPT_LISTS];
static uint8_t logic_upper[KEPT_LISTS];
/* each kept list's native sequences (the lock-on marks, the heart counter, the prizes): a polygon of them names
 * the program made with its own list, so a picture between two older lists is drawn with the newer one's, not
 * with the latest package's -- its pieces were left out of such pictures. logic_programs[i] is the row of list i */
static KhdaysSequenceImage program_rows[KEPT_LISTS][KSI_3D_PROGRAMS];
static uint8_t logic_programs[KEPT_LISTS] = {0, 1, 2};
_Static_assert(KEPT_LISTS == 3, "logic_programs names a row for each kept list");
static uint32_t logic_serial = ~0u;
static int logic_count, logic_cut;
static int logic_pair = -1; /* the older of the two lists the last picture was placed between (-1 none) */
static uint64_t logic_arrival; /* the VBlank of the package that brought the newest list (smooth_unblocked) */
/* how long the latest lists took from being made to being taken by the window, for picture_delay */
#define LATE_KEPT 32
static uint64_t logic_late[LATE_KEPT];
static int late_count, late_next;
static KhdaysG3dList between; /* the list being drawn, interpolated */
static KhdaysG3dInterp interp;
static const KhdaysFramePackage *latest; /* the package shown now */
static int latest_drawn_by_card;         /* its 3D was drawn by the graphics card */
static int backdrop_moving;              /* its one-screen picture has an animated backdrop */
/* That picture's settings buttons (KhdaysButton rectangles, 4 floats each, in the backdrop's
 * texels), the backdrop's size and anchor, and where the window drew the one picture
 * (khdays_present_draw: its left and width, in the renderer's logical units). */
static float *settings_buttons;
static int settings_button_count, settings_button_room;
static float button_picture_w, button_picture_h, button_ax, button_ay;
static int button_fit;
static float one_at_x, one_at_w;
/* the latest one picture's shapes, for khdays_present_stylus_at (the composition's arrays are the module's,
 * valid until the next frame; these stay) */
#define TOUCH_SHAPES_MAX 96
static KhdaysShape touch_shapes[TOUCH_SHAPES_MAX];
static KhdaysComposition touch_composition;
static uint64_t last_refresh; /* the game's time of the last picture */

/* The field's room change (Ov002_UpdateSceneFrame): a quad of the world's shape growing or shrinking about the
 * view's middle, and black rectangles round it over the DS's 256 columns only (a scaled W: widescreen neither
 * stretches nor covers them). While the wipe runs (the package's `field_wipe`), the picture made from a list
 * holding that quad -- its texture (A5I3 64 x 32, or its HD replacement), in screen space, its middle the
 * view's, 4:3 -- is black outside it over the window's width (`wipe`, in DS dots of the view). */
static struct {
    int on;
    float x0, y0, x1, y1;
} wipe, wipe_next;

static int wipe_polygon(const KhdaysG3dPolygon *p, const KhdaysG3dVertex *v)
{
    const char *name;
    float x0, x1, y0, y1, w, h;
    if (p->count < 3 || (p->flags & (KHDAYS_G3D_HUD | KHDAYS_G3D_MOD)) || ((p->tex >> 26) & 7u) != 6u ||
        ((p->tex >> 20) & 7u) != 3u || ((p->tex >> 23) & 7u) != 2u) {
        return 0; /* the shape: A5I3, 64 x 32 */
    }
    if (p->replacement >= 0) {
        name = khdays_textures_name(p->replacement);
        if (name == NULL || SDL_strstr(name, "ba/tr/") == NULL || SDL_strstr(name, "_wipe") == NULL) {
            return 0;
        }
    }
    x0 = x1 = v[0].x;
    y0 = y1 = v[0].y;
    for (int k = 0; k < p->count; ++k) {
        if (SDL_fabsf(v[k].w - v[0].w) > 0.5f) {
            return 0; /* not drawn in screen space */
        }
        x0 = SDL_min(x0, v[k].x);
        x1 = SDL_max(x1, v[k].x);
        y0 = SDL_min(y0, v[k].y);
        y1 = SDL_max(y1, v[k].y);
    }
    w = x1 - x0;
    h = y1 - y0;
    if (w < 2.0f || h < 2.0f || SDL_fabsf((x0 + x1) / 2 - W / 2.0f) > 1.5f ||
        SDL_fabsf((y0 + y1) / 2 - H / 2.0f) > 1.5f) {
        return 0; /* the view's middle */
    }
    /* 4:3, unless cut at the top and bottom of the view (then wider than it, and centred) */
    return SDL_fabsf(w / h - 4.0f / 3.0f) < 0.04f || (y0 <= 0.5f && y1 >= (float)H - 0.5f && w >= (float)W - 1.0f);
}

static void find_wipe(const KhdaysG3dList *list)
{
    SDL_zero(wipe_next);
    if (list == NULL || list->polys == NULL || list->verts == NULL) {
        return;
    }
    for (int i = 0; i < list->npolys; ++i) {
        const KhdaysG3dPolygon *p = &list->polys[i];
        const KhdaysG3dVertex *v = &list->verts[p->first];
        if (p->first < 0 || p->first + p->count > list->nverts || !wipe_polygon(p, v)) {
            continue;
        }
        for (int k = 0; k < p->count; ++k) {
            if (!wipe_next.on) {
                wipe_next.x0 = wipe_next.x1 = v[k].x;
                wipe_next.y0 = wipe_next.y1 = v[k].y;
                wipe_next.on = 1;
            }
            wipe_next.x0 = SDL_min(wipe_next.x0, v[k].x);
            wipe_next.x1 = SDL_max(wipe_next.x1, v[k].x);
            wipe_next.y0 = SDL_min(wipe_next.y0, v[k].y);
            wipe_next.y1 = SDL_max(wipe_next.y1, v[k].y);
        }
        return; /* the game draws one */
    }
}

/* Black outside the wipe's quad over `over`, the picture at `at` (logical units; the DS's 192 lines its
 * height), the DS's columns in its middle. Half a dot inside the quad's edge: its border texels are the
 * cover's black anyway. */
static void draw_wipe(const SDL_FRect *at, const SDL_FRect *over)
{
    const float k = at->h / (float)H, ds0 = at->x + (at->w - (float)W * k) / 2;
    const float x0 = ds0 + (wipe.x0 + 0.5f) * k, x1 = ds0 + (wipe.x1 - 0.5f) * k;
    const float left = over->x, right = over->x + over->w, top = over->y, bottom = over->y + over->h;
    /* (a quad cut at the view's top and bottom reaches past them: nothing black outside `over`) */
    const float y0 = SDL_clamp(at->y + (wipe.y0 + 0.5f) * k, top, bottom);
    const float y1 = SDL_clamp(at->y + (wipe.y1 - 0.5f) * k, top, bottom);
    const SDL_FRect bands[4] = {{left, top, right - left, SDL_max(y0 - top, 0.0f)},
                                {left, y1, right - left, SDL_max(bottom - y1, 0.0f)},
                                {left, y0, SDL_max(x0 - left, 0.0f), SDL_max(y1 - y0, 0.0f)},
                                {x1, y0, SDL_max(right - x1, 0.0f), SDL_max(y1 - y0, 0.0f)}};
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    for (int i = 0; i < 4; ++i) {
        if (bands[i].w > 0.0f && bands[i].h > 0.0f) {
            SDL_RenderFillRect(renderer, &bands[i]);
        }
    }
}

static void fps_count(void); /* Video: Show FPS (below) */

/* How the camera went from list `a` to list `b` (their view matrices: a world point w is w R + t in
 * the camera's space, which looks down -z): the cosine of the angle it turned, how far its matrix's
 * translation moved, and the point on its view axis it turned about -- `pivot` that point's distance
 * in front, `drift` how far it then is from b's view axis, `depth` its distance in front of b. */
typedef struct CameraStep {
    double cosine, moved, pivot, drift, depth;
} CameraStep;

static int camera_step(const KhdaysG3dList *a, const KhdaysG3dList *b, CameraStep *step);
static int camera_cut(const KhdaysG3dList *a, const KhdaysG3dList *b);

/* KHDAYS_FRAME_LOG=1 writes a line per picture to saves/logs/frames-<time>.log. */
static FILE *frame_log;
static int frame_log_tried;

static void log_picture(const char *what, double alpha)
{
    if (!frame_log_tried) {
        frame_log_tried = 1;
        if (SDL_getenv("KHDAYS_FRAME_LOG") != NULL) {
            char path[160];
            SDL_Time now;
            SDL_DateTime t;
            SDL_GetCurrentTime(&now);
            SDL_TimeToDateTime(now, &t, true);
            SDL_snprintf(path, sizeof(path), "saves/logs/frames-%04d%02d%02d-%02d%02d%02d.log", t.year, t.month, t.day,
                         t.hour, t.minute, t.second);
            SDL_CreateDirectory("saves/logs");
            frame_log = fopen(path, "w");
            if (frame_log != NULL) {
                fprintf(frame_log, "# ms (the game's time), logic frame, alpha, polygons placed between / all, what, "
                                   "the two lists' times, the camera's step, the newer list's flushes, a cut\n");
            }
        }
    }
    if (frame_log != NULL) {
        /* the camera's step between the two lists (camera_step): the degrees it turned, its move, and
         * the point it turned about */
        CameraStep step = {1.0, 0.0, 0.0, 0.0, 0.0};
        const int a = logic_pair >= 0 ? logic_pair : logic_count >= 2 ? logic_count - 2 : 0, b = a + 1;
        if (logic_count >= 2) {
            camera_step(&logic_list[a], &logic_list[b], &step);
        }
        fprintf(frame_log,
                "%.3f %u %.3f %d/%d %s %.3f %.3f moved %.4f turned %.3f pivot %.3f drift %.4f depth %.3f %d %d\n",
                (double)khdays_clock_cycles() * 1000.0 / KHDAYS_CLOCK_HZ, logic_serial, alpha, interp.matched,
                interp.polygons, what, (double)logic_time[a] * 1000.0 / KHDAYS_CLOCK_HZ,
                (double)logic_time[b] * 1000.0 / KHDAYS_CLOCK_HZ, step.moved,
                acos(step.cosine > 1.0    ? 1.0
                     : step.cosine < -1.0 ? -1.0
                                          : step.cosine) *
                    180.0 / 3.14159265358979,
                step.pivot, step.drift, step.depth, logic_list[b].flushes, logic_cut);
    }
}

/* Takes a package's 3D list as the newest game frame's, when its serial changed. */
static void note_logic_frame(const KhdaysFramePackage *p)
{
    int at = logic_count;
    if (!(p->wants & KHDAYS_WANT_3D) || p->list3d_serial == logic_serial) {
        return;
    }
    for (int n = 0; n < shot_count; ++n) {
        if (shots[n].after > 0) {
            return; /* KHDAYS_SHOTS_BETWEEN: the same game frames until its pictures are taken */
        }
    }
    if (at == KEPT_LISTS) {
        const KhdaysG3dList oldest = logic_list[0]; /* its memory reused for the copy */
        const uint8_t oldest_programs = logic_programs[0];
        for (int i = 0; i + 1 < KEPT_LISTS; ++i) {
            logic_list[i] = logic_list[i + 1];
            logic_time[i] = logic_time[i + 1];
            logic_upper[i] = logic_upper[i + 1];
            logic_programs[i] = logic_programs[i + 1];
        }
        logic_list[--at] = oldest;
        logic_programs[at] = oldest_programs;
    }
    logic_serial = p->list3d_serial;
    logic_arrival = p->time;
    if (!khdays_g3d_list_copy(&logic_list[at], &p->list3d)) {
        logic_count = 0; /* out of memory: no interpolation until there are two lists again */
        return;
    }
    logic_time[at] = p->list3d_time;
    logic_upper[at] = p->upper;
    memcpy(program_rows[logic_programs[at]], p->sequence3d_images, sizeof(program_rows[0]));
    /* a cut (the game's, the camera's, or the 3D on the other screen: the 3D on both screens, one VBlank the
     * upper's, the next the lower's): nothing between it and the lists before, which are let go -- drawn after it,
     * they would show what the screens had before it, their textures perhaps gone */
    logic_cut = at > 0 && (p->list3d_cut || p->upper != logic_upper[at - 1] || logic_time[at] <= logic_time[at - 1] ||
                           camera_cut(&logic_list[at - 1], &logic_list[at]));
    if (logic_cut) {
        const KhdaysG3dList kept = logic_list[0];
        const uint8_t kept_programs = logic_programs[0];
        logic_list[0] = logic_list[at];
        logic_list[at] = kept;
        logic_programs[0] = logic_programs[at];
        logic_programs[at] = kept_programs;
        logic_time[0] = logic_time[at];
        logic_upper[0] = logic_upper[at];
        at = 0;
    }
    logic_count = at + 1;
    if (khdays_clock_cycles() > p->list3d_time) {
        /* (the game's time as the window takes it: the package waits for the window's next refresh) */
        logic_late[late_next] = khdays_clock_cycles() - p->list3d_time;
        late_next = (late_next + 1) % LATE_KEPT;
        late_count += late_count < LATE_KEPT;
    }
}

/* How long ago (the game's clock) a picture shows: the latest game frame's length and the longest the latest lists
 * took to be taken (one more than two game frames late, a hitch, not counted). */
static uint64_t picture_delay(void)
{
    const uint64_t period = logic_time[logic_count - 1] - logic_time[logic_count - 2];
    uint64_t late = 0;
    for (int i = 0; i < late_count; ++i) {
        if (logic_late[i] <= 2 * period && logic_late[i] > late) {
            late = logic_late[i];
        }
    }
    return period + late;
}

static int camera_step(const KhdaysG3dList *a, const KhdaysG3dList *b, CameraStep *step)
{
    double r[3][3], s[3][3], m[3][3], t1[3], t2[3], c[3], trace = 0.0, moved = 0.0, along;
    if (a->flushes == 0 || b->flushes == 0) {
        return 0;
    }
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            r[i][j] = (double)a->camera[3 * i + j] / 4096.0;
            s[i][j] = (double)b->camera[3 * i + j] / 4096.0;
        }
        t1[i] = (double)a->camera[9 + i] / 4096.0;
        t2[i] = (double)b->camera[9 + i] / 4096.0;
        moved += (t2[i] - t1[i]) * (t2[i] - t1[i]);
    }
    /* m = r^T s takes a's camera space to b's: q2 = (q1 - t1) m + t2 */
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            m[i][j] = r[0][i] * s[0][j] + r[1][i] * s[1][j] + r[2][i] * s[2][j];
        }
        trace += m[i][i];
    }
    for (int j = 0; j < 3; ++j) {
        c[j] = t2[j] - (t1[0] * m[0][j] + t1[1] * m[1][j] + t1[2] * m[2][j]);
    }
    /* a's axis point (0, 0, -d) lands at c - d m[2]: the d that keeps it nearest b's axis */
    along = m[2][0] * m[2][0] + m[2][1] * m[2][1];
    step->cosine = (trace - 1.0) / 2.0; /* trace(r^T s) = 1 + 2 cos(angle) */
    step->moved = sqrt(moved);
    step->pivot = along > 1e-9 ? (m[2][0] * c[0] + m[2][1] * c[1]) / along : 0.0;
    step->drift = hypot(c[0] - step->pivot * m[2][0], c[1] - step->pivot * m[2][1]);
    step->depth = step->pivot * m[2][2] - c[2];
    return 1;
}

/* Whether the camera cut between two lists: it turned more than the field camera can in one game
 * frame (Ov002_Camera_UpdateFollow caps its turn at 0xa00, 14.06 degrees), or it moved more than 1.0
 * (normal frames move at most about 0.05, a cutscene's cuts 3.2 or more) other than by turning about
 * a point in front of it that stays in the middle of the view (the field camera turned around the
 * player: that point moves no more than 1.0, nearer or aside). */
static int camera_cut(const KhdaysG3dList *a, const KhdaysG3dList *b)
{
    CameraStep step;
    if (!camera_step(a, b, &step)) {
        return 0;
    }
    if (step.cosine < cos(14.0625 * 3.14159265358979 / 180.0)) {
        return 1;
    }
    return step.moved > 1.0 && !(step.pivot > 0.0 && step.drift <= 1.0 && fabs(step.depth - step.pivot) <= 1.0);
}

/* The smooth pace without VSync: while the screen's lock holds (clock.h: the game's VBlanks a few ms
 * before the screen's refreshes, at 60, 120 or 240 Hz), each package is drawn as it comes, as at the DS's
 * pace -- presented without waiting (MAILBOX), shown at the coming refresh -- and with more than one
 * refresh a VBlank a picture is drawn at each refresh between packages (khdays_present_between_due_ms).
 * With VSync the window's thread waited in each present for most of a refresh, the presses with it, and
 * each picture was shown a refresh after it was drawn. The refreshes a VBlank, or 0 (the lock off: the
 * screen at 75 or 144 Hz, a session, the time held; KHDAYS_SMOOTH_VSYNC=1) -- VSync then, as before. */
static int smooth_unblocked(void)
{
    static int vsync = -1;
    if (vsync < 0) {
        const char *v = SDL_getenv("KHDAYS_SMOOTH_VSYNC");
        vsync = v != NULL && v[0] != '\0' && v[0] != '0';
    }
    return vsync ? 0 : khdays_clock_screen_refreshes();
}

/* The list to draw for a picture now: one placed between the two kept game frames about the time it shows
 * (picture_delay), or NULL to draw the package's own (at the DS's pace, without two lists since a cut, or once the
 * newest is reached). */
static const KhdaysG3dList *picture_list(const KhdaysFramePackage *p, double *alpha)
{
    uint64_t now, delay, at_time;
    int forced = 0, a;
    *alpha = 1.0;
    logic_pair = -1;
    for (int n = 0; n < shot_count; ++n) {
        forced |= shots[n].after > 0; /* KHDAYS_SHOTS_BETWEEN: the game frames kept */
    }
    if (video.picture_ds || !(p->wants & KHDAYS_WANT_3D) || logic_count < 2 ||
        (p->list3d_serial != logic_serial && !forced)) {
        return NULL;
    }
    now = khdays_clock_cycles();
    if (smooth_unblocked() > 0 && !forced) {
        /* at the screen's refreshes (smooth_unblocked): between the two latest lists, the newer's share by
         * the refreshes since its package came (each picture shown at the refresh after it, the same time
         * on), a refresh's share already at the first -- at 60 Hz half, then the newer whole at the next
         * package, evenly; with a new list each VBlank (a press's early frame), the newest at once */
        const double refresh = (double)KHDAYS_CYCLES_PER_FRAME / smooth_unblocked();
        const double since = (double)(now > logic_arrival ? now - logic_arrival : 0u);
        const double period = (double)(logic_time[logic_count - 1] - logic_time[logic_count - 2]);
        const double x = (floor(since / refresh + 0.5) + 1.0) * refresh / period;
        if (x >= 0.999) {
            return NULL; /* the newest reached */
        }
        a = logic_count - 2;
        logic_pair = a;
        *alpha = x;
        khdays_g3d_interp_pair(&interp, logic_time[a], logic_time[a + 1]); /* else a pair named before is kept */
        if (!khdays_g3d_interpolate(&interp, &logic_list[a], &logic_list[a + 1], (float)*alpha, &between)) {
            return NULL;
        }
        return &between;
    }
    delay = picture_delay();
    at_time = forced ? logic_time[logic_count - 2] : now > delay ? now - delay : 0;
    if (at_time >= logic_time[logic_count - 1]) {
        return NULL; /* the newest reached */
    }
    for (a = logic_count - 2; a > 0 && at_time < logic_time[a]; --a) {
    }
    logic_pair = a;
    *alpha = at_time <= logic_time[a] ? 0.0
                                      : (double)(at_time - logic_time[a]) / (double)(logic_time[a + 1] - logic_time[a]);
    for (int n = 0; n < shot_count; ++n) {
        if (shots[n].after > 0) {
            *alpha = shots[n].after > 1 ? (double)(5 - shots[n].after) * 0.25 : 0.999; /* KHDAYS_SHOTS_BETWEEN */
        }
    }
    khdays_g3d_interp_pair(&interp, logic_time[a], logic_time[a + 1]); /* the same two again: their match kept */
    if (!khdays_g3d_interpolate(&interp, &logic_list[a], &logic_list[a + 1], (float)*alpha, &between)) {
        return NULL;
    }
    return &between;
}

static void present(const KhdaysFramePackage *p, int first);

/* Video: Show FPS -- counts the pictures shown (khdays_present_draw), over half a second at a time. */
static unsigned fps_pictures;
static int fps_shown;
static Uint64 fps_since;

static void fps_count(void)
{
    const Uint64 now = SDL_GetTicksNS();
    ++fps_pictures;
    if (fps_since == 0) {
        fps_since = now;
    } else if (now - fps_since >= 500000000u) {
        fps_shown = (int)(fps_pictures / ((double)(now - fps_since) / 1e9) + 0.5);
        fps_pictures = 0;
        fps_since = now;
    }
}

/* The session log's speed line, every SPEED_EVERY_NS of pictures: the pictures a second, the game's VBlanks a
 * second beside them (a game at full speed under slow pictures is the card's work, not the game's), the longest
 * wait between two pictures, and what they were drawn with -- the screens as shown, each scale as used (not as
 * set: a weaker card's cap, a lower screen shown whole), Fast 2D as set and how many screens it composed, a mod's
 * finer tiles (they turn Fast 2D off for their pictures). A log sent in then says what a slow device is doing
 * without its owner reading settings out. A wait over SPEED_AWAY_NS (the game put away, a loading) or the
 * settings menu (it draws while the game stands still) starts the count again. The game's pictures the card's
 * 2D composed are counted where they are made (present(), a package's or a refresh's), not at the window's
 * pictures: none in a line means the CPU's renderer drew them, and the scales said are then the last tried. */
#define SPEED_EVERY_NS 20000000000u
#define SPEED_AWAY_NS 2000000000u
static struct {
    Uint64 since, last, gap_most;
    unsigned pictures, finer, by_card, composed, coarse;
    uint32_t first_frame;
    /* as present() last drew */
    int n2d, n2d_b, n3d;
    const char *screens;
} speed;

static void speed_drew(const char *shown_as, int n2d, int n2d_b, int n3d, int finer)
{
    speed.screens = shown_as;
    speed.n2d = n2d;
    speed.n2d_b = n2d_b;
    speed.n3d = n3d;
    ++speed.by_card;
    speed.finer += finer != 0;
}

static void speed_count(void)
{
    const Uint64 now = SDL_GetTicksNS();
    if (!khdays_log_on() || latest == NULL) {
        return;
    }
    if (speed.since == 0 || now - speed.last > SPEED_AWAY_NS || khdays_settings_is_open()) {
        speed.since = speed.last = now;
        speed.gap_most = 0;
        speed.pictures = speed.finer = speed.by_card = 0;
        speed.first_frame = latest->frame;
        khdays_gfx_render_coarse_counts(&speed.composed, &speed.coarse);
        return;
    }
    ++speed.pictures;
    speed.gap_most = SDL_max(speed.gap_most, now - speed.last);
    speed.last = now;
    if (now - speed.since >= SPEED_EVERY_NS) {
        unsigned composed, coarse;
        khdays_gfx_render_coarse_counts(&composed, &coarse);
        const double s = (double)(now - speed.since) / 1e9;
        const char *const fast = video.fast_2d == KHDAYS_FAST_2D_ON    ? "on"
                                 : video.fast_2d == KHDAYS_FAST_2D_OFF ? "off"
                                 : fast_2d_auto                        ? "auto (a weaker card: on)"
                                                                       : "auto (off)";
        khdays_log("speed: %.0f pictures a second, the game's VBlanks %.0f, the longest wait %.0f ms, over %.0f s; "
                   "%s, the 2D at %dx (the lower screen's at %dx), the 3D at %dx; Fast 2D %s, used for %u of %u "
                   "screens composed; the card's 2D composed %u pictures, %u with a mod's finer tiles; "
                   "%s pace, antialiasing %s",
                   speed.pictures / s, (double)(uint32_t)(latest->frame - speed.first_frame) / s,
                   (double)speed.gap_most / 1e6, s, speed.screens != NULL ? speed.screens : "?", speed.n2d,
                   speed.n2d_b, speed.n3d, fast, coarse - speed.coarse, composed - speed.composed, speed.by_card,
                   speed.finer, video.picture_ds ? "the DS's" : "smooth",
                   video.antialiasing > 1 ? "on" : "off");
        speed.since = now;
        speed.gap_most = 0;
        speed.pictures = speed.finer = speed.by_card = 0;
        speed.first_frame = latest->frame;
        speed.composed = composed;
        speed.coarse = coarse;
    }
}

int khdays_present_fps(int *pictures)
{
    *pictures = fps_shown;
    return video.show_fps;
}

/* The game's pause over an HD scene's paused video: the video's picture as RGBA, taken once a pause
 * (-1 when none could be), in two buffers used in turn, so the next pause's picture is a backdrop
 * the card has not kept (gfx_render.c knows a backdrop by its address). */
static uint8_t *paused_rgba[2];
static size_t paused_capacity[2];
static int paused_turn, paused_w, paused_h, paused_got;

/* One screen: the video's picture behind everything, fitted inside the picture as the video shows,
 * and no 3D. The pause's panel is the upper screen's 2D (seen: engine A's BG3 over the scene's 3D,
 * the 3D alone darkened), which the situation's shapes draw over it; the scene the game holds under
 * the pause is its 3D. */
static void under_paused_video(KhdaysOneScreenDraw *one)
{
    if (paused_got == 0) {
        paused_turn ^= 1;
        uint8_t **rgba = &paused_rgba[paused_turn];
        paused_got = khdays_hd_picture_rgba(rgba, &paused_capacity[paused_turn], &paused_w, &paused_h) ? 1 : -1;
    }
    if (paused_got > 0) {
        one->backdrop = paused_rgba[paused_turn];
        one->backdrop_w = paused_w;
        one->backdrop_h = paused_h;
        one->backdrop_ax = one->backdrop_ay = 0.5f;
        one->backdrop_fit = 1;
        one->animated = 0;
        one->picture_w = one->picture_h = 0;
        one->pieces = NULL;
        one->piece_count = 0;
    }
    one->hide3d_all = 1;
}

/* The Moogle Shop's timings, in the session log every 5 seconds while it shows: the game's pictures that
 * reached the window and the VBlanks they cover, the pictures drawn (present: the one-screen picture's
 * situation and composition, the card's 3D and 2D), the window's drawing over them and its presenting,
 * and the shop's screens composed apart (onescreen.c). Each picture of the shop over 25 ms is noted too. */
static struct {
    Uint64 since;
    unsigned packages, presents, redraws, slow;
    uint32_t first_frame, last_frame;
    Uint64 present_ns, present_most, drawing_ns, drawing_most, presenting_ns, presenting_most;
} perf;
static Uint64 package_ns; /* when the latest package came */
static int between_drawn;  /* the pictures drawn since, at the refreshes between packages (smooth_unblocked) */

static void perf_tick(void)
{
    const Uint64 now = SDL_GetTicksNS();
    static int asked = -1; /* KHDAYS_PERF: the timings wherever the game is, not only in the shop */
    if (asked < 0) {
        asked = SDL_getenv("KHDAYS_PERF") != NULL;
    }
    if (!khdays_shop_screen_shown() && !asked) {
        if (perf.since != 0) {
            unsigned jobs, alike;
            double ms, most;
            khdays_onescreen_shop_work(&jobs, &ms, &most, &alike); /* (forgotten) */
        }
        SDL_zero(perf);
        return;
    }
    if (perf.since == 0) {
        perf.since = now;
        return;
    }
    if (now - perf.since >= 5000000000u) {
        const double s = (double)(now - perf.since) / 1e9;
        unsigned jobs, alike;
        double ms, most;
        khdays_onescreen_shop_work(&jobs, &ms, &most, &alike);
        khdays_log("%s: timings over %.1f s: the game's pictures %.0f a second (its VBlanks %.0f), pictures drawn "
                   "%.0f, window %.0f; a picture %.2f ms (most %.2f), the window's drawing %.2f ms (most %.2f), "
                   "presenting %.2f ms (most %.2f); over 25 ms: %u; the DS's screens composed %u times, %.2f ms each "
                   "(most %.2f), %u pictures alike",
                   khdays_shop_screen_shown() ? "shop" : "perf", s, perf.packages / s,
                   perf.packages ? (double)(perf.last_frame - perf.first_frame + 1u) / s : 0.0,
                   perf.presents / s, perf.redraws / s, perf.presents ? perf.present_ns / 1e6 / perf.presents : 0.0,
                   perf.present_most / 1e6, perf.redraws ? perf.drawing_ns / 1e6 / perf.redraws : 0.0,
                   perf.drawing_most / 1e6, perf.redraws ? perf.presenting_ns / 1e6 / perf.redraws : 0.0,
                   perf.presenting_most / 1e6, perf.slow, jobs, jobs ? ms / jobs : 0.0, most, alike);
        SDL_zero(perf);
        perf.since = now;
    }
}

void khdays_present_redraw_took(uint64_t drawing_ns, uint64_t presenting_ns)
{
    if (perf.since == 0) {
        return;
    }
    ++perf.redraws;
    perf.drawing_ns += drawing_ns;
    perf.presenting_ns += presenting_ns;
    perf.drawing_most = drawing_ns > perf.drawing_most ? drawing_ns : perf.drawing_most;
    perf.presenting_most = presenting_ns > perf.presenting_most ? presenting_ns : perf.presenting_most;
    if (drawing_ns + presenting_ns > 25000000u) {
        ++perf.slow;
    }
    perf_tick();
}

void khdays_present_package(const KhdaysFramePackage *p)
{
    if (!khdays_movie_hd_scene_paused()) {
        paused_got = 0; /* the next pause takes the video's picture anew */
    }
    if (!package_waits(p)) {
        note_logic_frame(p); /* (a list that waits is its view's once its own package is drawn) */
    }
    latest = p;
    package_ns = SDL_GetTicksNS();
    between_drawn = 0;
    if (perf.since != 0) {
        if (perf.packages++ == 0) {
            perf.first_frame = p->frame;
        }
        perf.last_frame = p->frame;
    }
    present(p, 1);
}

int khdays_present_smooth(void)
{
    return !video.picture_ds && latest != NULL && latest_drawn_by_card && logic_count >= 2;
}

int khdays_present_settings_button(void)
{
    return latest != NULL && one_drawn && settings_button_count > 0;
}

int khdays_present_settings_button_at(float x, float y)
{
    float lx = 0.0f, ly = 0.0f, s, bx, by;
    if (!khdays_present_settings_button() || renderer == NULL || one_at_w <= 0.0f || button_picture_w <= 0.0f ||
        !SDL_RenderCoordinatesFromWindow(renderer, x, y, &lx, &ly)) {
        return 0;
    }
    /* the window's point in the one picture, then in the backdrop that covers it or fits in it
     * (gfx_render.c) */
    s = (one_at_w / button_picture_w > (float)H / button_picture_h) != (button_fit != 0) ? one_at_w / button_picture_w
                                                                                         : (float)H / button_picture_h;
    bx = (lx - one_at_x - (one_at_w - button_picture_w * s) * button_ax) / s;
    by = (ly - ((float)H - button_picture_h * s) * button_ay) / s;
    for (int b = 0; b < settings_button_count; ++b) {
        const float *r = &settings_buttons[4 * b];
        if (bx >= r[0] && bx < r[2] && by >= r[1] && by < r[3]) {
            return 1;
        }
    }
    return 0;
}

int khdays_present_stylus_at(float nx, float ny, int *ds_x, int *ds_y)
{
    SDL_Window *own;
    int w = 0, h = 0, screen = -1;
    float lx = 0.0f, ly = 0.0f, sx = 0.0f, sy = 0.0f;
    if (!khdays_present_one_picture() || renderer == NULL || one_at_w <= 0.0f ||
        (own = SDL_GetRenderWindow(renderer)) == NULL || !SDL_GetWindowSize(own, &w, &h) || w <= 0 || h <= 0 ||
        !SDL_RenderCoordinatesFromWindow(renderer, nx * (float)w, ny * (float)h, &lx, &ly)) {
        return 0;
    }
    /* the picture is drawn at one_at_x, a logical unit a DS dot of it (present) */
    if (!khdays_composition_touch(&touch_composition, lx - one_at_x, ly, &screen, &sx, &sy) || screen != (int)KOS_LOWER) {
        return 0;
    }
    *ds_x = SDL_clamp((int)SDL_floorf(sx), 0, KHDAYS_FRAME_W - 1);
    *ds_y = SDL_clamp((int)SDL_floorf(sy), 0, KHDAYS_FRAME_H - 1);
    return 1;
}

int khdays_present_backdrop_moving(void)
{
    return latest != NULL && backdrop_moving;
}

int khdays_present_refresh_backdrop(void)
{
    /* while the game's pictures keep coming (one at each of its VBlanks: within a VBlank and a half), each
     * draws the backdrop as it is then: drawing it again between them only drew the whole picture -- its
     * 3D, its 2D -- two and three times as often (a display faster than the game's 60) */
    if (!khdays_present_backdrop_moving() || SDL_GetTicksNS() - package_ns < 25000000u) {
        return 0;
    }
    present(latest, 0);
    return 1;
}

int khdays_present_settling(void)
{
    return latest != NULL && video.one_screen && khdays_onescreen_settling(latest);
}

void khdays_present_refresh_now(void)
{
    if (latest != NULL) {
        present(latest, 0);
    }
}

int khdays_present_waiting(void)
{
    return latest != NULL && (latest_waits || still_ends != 0u);
}

int khdays_present_refresh_settling(void)
{
    static uint32_t refreshed_at;
    const uint32_t now = khdays_events_vblank_count();
    if (latest != NULL && latest_waits) {
        if (package_waits(latest)) {
            return 0;
        }
        present(latest, 1); /* its wait is over: drawn for the first time */
        return 1;
    }
    if (latest != NULL && still_ends != 0u) {
        if (SDL_GetTicksNS() < still_ends) {
            return 0;
        }
        present(latest, 0); /* a change of scene's still is over (gfx_render.h): engine B's own picture */
        return 1;
    }
    if (!khdays_present_settling() || now == refreshed_at) {
        return 0; /* (once a VBlank) */
    }
    refreshed_at = now;
    present(latest, 0);
    return 1;
}

/* Without VSync at the smooth pace, when the next picture between packages is due (SDL's ns), at each
 * of the screen's refreshes a VBlank but the package's own (120 Hz: one, 240: three); 0 for none. */
static Uint64 between_due_ns(void)
{
    const int refreshes = smooth_unblocked();
    if (refreshes < 2 || between_drawn + 1 >= refreshes || !khdays_present_smooth()) {
        return 0;
    }
    return package_ns + (Uint64)((double)(between_drawn + 1) * (double)KHDAYS_CYCLES_PER_FRAME / KHDAYS_CLOCK_HZ *
                                 1e9 / refreshes);
}

int khdays_present_smooth_unblocked(void)
{
    return khdays_present_smooth() && smooth_unblocked() > 0;
}

int khdays_present_between_due_ms(int most)
{
    const Uint64 due = between_due_ns(), now = SDL_GetTicksNS();
    if (due == 0) {
        return most;
    }
    if (due <= now) {
        return 0;
    }
    {
        const Uint64 ms = (due - now + 999999u) / 1000000u;
        return ms < (Uint64)most ? (int)ms : most;
    }
}

int khdays_present_refresh(void)
{
    const uint64_t now = khdays_clock_cycles();
    if (!khdays_present_smooth() || now == last_refresh) {
        return 0; /* the game's time stands still (paused): keep the same picture */
    }
    if (smooth_unblocked() > 0) {
        const Uint64 due = between_due_ns();
        if (due == 0 || SDL_GetTicksNS() < due) {
            return 0; /* the packages draw the rest */
        }
        ++between_drawn;
    }
    present(latest, 0);
    return 1;
}

/* Whether the frame's 2D has tiles a mod draws instead (runtime/mods/tiles2d.h), or elements
 * finer than the DS's pixels (KES_FINE: a mod's font). */
static int has_hd_tiles(const KhdaysFramePackage *p)
{
    for (size_t i = 0; i < SDL_arraysize(p->hd2d); ++i) {
        if (p->hd2d[i] != 0u) {
            return 1;
        }
    }
    for (int s = 0; s < 2; ++s) {
        for (uint32_t i = 0; i < p->elements[s].count; ++i) {
            if (p->elements[s].records[i * KE_WORDS + KE_SLOT] & KES_FINE) {
                return 1;
            }
        }
    }
    return 0;
}
static void present_now(const KhdaysFramePackage *p, int first);

/* Whether `p` is not drawn yet, the screens left as they are (gfx_render.h khdays_gfx_render_waits): until
 * the game's VBlanks have passed, whether or not another package comes. */
static int package_waits(const KhdaysFramePackage *p)
{
    /* (nor past this long by the clock: the game's VBlanks stand still while it is held or put away) */
    static const Uint64 at_most_ns = 150u * 1000000u;
    static uint32_t waited_frame = ~0u;
    static Uint64 waited_since;
    const uint32_t count = khdays_events_vblank_count();
    const Uint64 now = SDL_GetTicksNS();
    if (!(port2d_ready && port2d_drawn && (p->wants & KHDAYS_WANT_2D) != 0u &&
          khdays_gfx_render_waits(p, count > p->frame ? count : p->frame))) {
        return 0;
    }
    if (p->frame != waited_frame) {
        waited_frame = p->frame;
        waited_since = now;
    }
    return now - waited_since < at_most_ns;
}

/* Draws package `p`. `first` is set the first time (so its shots and profile
 * are counted only once). Timed while the Moogle Shop shows (perf). */
static void present(const KhdaysFramePackage *p, int first)
{
    const Uint64 start = SDL_GetTicksNS();
    present_now(p, first);
    if (perf.since != 0) {
        const Uint64 took = SDL_GetTicksNS() - start;
        ++perf.presents;
        perf.present_ns += took;
        perf.present_most = took > perf.present_most ? took : perf.present_most;
    }
    perf_tick();
}

/* An HD video covers the window and the lower display keeps what it has (khdays_present_draw): the game's screens
 * under it are not made. On a Retroid Pocket Duo Lite (Adreno 610) they took up to 300 ms a picture and the video
 * showed 4 to 13 of its 30 pictures a second. Not with KHDAYS_SHOTS (the screens asked for by frame). */
static int under_video; /* the newest package was not made for it */

static int video_covers(void)
{
    const int paused = khdays_movie_hd_scene_paused(); /* (first: the pause is of a video that shows) */
    return khdays_movie_hd_showing() && !paused;
}

static void present_now(const KhdaysFramePackage *p, int first)
{
    const uint32_t full = KHDAYS_WANT_3D | KHDAYS_WANT_COMPOSITION;
    int scale;
    Uint64 start;
    double alpha;
    const KhdaysG3dList *list;
    latest_waits = package_waits(p);
    if (latest_waits) {
        return; /* a VBlank between two views of the 3D on both screens: the screens stay as they are */
    }
    under_video = port2d_ready && port2d_mode == 1 && shot_count == 0 && video_covers();
    if (under_video) {
        /* the situation still followed, for the touch controls and Auto */
        khdays_onescreen_note_pause(p);
        khdays_onescreen_decide(p);
        last_refresh = khdays_clock_cycles();
        latest_drawn_by_card = 0; /* (no pictures between two frames) */
        under_page = 0;
        still_ends = 0; /* (no still to end: the picture after the video is the newest) */
        /* what is kept of the pictures before the video is not of the frame before the one after it */
        one_made = 0;
        khdays_gfx_render_forget_kept();
        return;
    }
    list = picture_list(p, &alpha);
    picture_alpha = alpha;
    {
        /* KHDAYS_TEST_GPU_LOST=FRAME: at that frame, pretend the card was lost, to check the port remakes its
         * renderer and carries on */
        static long lost_at = -2;
        if (lost_at == -2) {
            const char *v = SDL_getenv("KHDAYS_TEST_GPU_LOST");
            lost_at = v != NULL ? SDL_strtol(v, NULL, 10) : -1;
        }
        if (lost_at >= 0 && first && p->frame >= (uint32_t)lost_at) {
            lost_at = -1;
            SDL_SetError("KHDAYS_TEST_GPU_LOST (0x887A0006)");
            check_lost();
            return;
        }
    }
    last_refresh = khdays_clock_cycles();
    log_picture(list != NULL ? "between" : logic_cut ? "cut" : "newest", alpha);
    khdays_raster3d_use_list(list, list != NULL && logic_pair >= 0 ? program_rows[logic_programs[logic_pair + 1]] : NULL);
    const int had_2d = port2d_drawn, had_one = one_drawn;
    latest_drawn_by_card = 0;
    port2d_drawn = 0;
    under_page = 0;
#if defined(__ANDROID__)
    if (two_displays && first && title_screens(p) != title_one) {
        title_one = !title_one;
        khdays_present_set_video(&given_video); /* the title made as on one screen, or no longer */
    }
#endif
    if (port2d_ready && (p->wants & KHDAYS_WANT_2D)) {
        /* Engine A's 3D is drawn at N x (also at 1x: the software 3D is off
         * while the window draws it), then composed with the 2D. With
         * KHDAYS_GFX=check at 1x the software 3D is used instead, to compare
         * the 2D with the 2D engines' exactly. */
        int n = scale_now();
        /* 8 bits per channel when a mod's HD textures are drawn (not when
         * comparing with the old way, which keeps the DS's 6) */
        khdays_raster3d_set_fine(port2d_mode == 1 && khdays_textures_replacements() > 0);
        KhdaysComposition composition;
        KhdaysOneScreenDraw one;
        int drawn, picture = 0;
        SDL_zero(composition);
        SDL_zero(one);
        one_drawn = 0;
        backdrop_moving = 0;
        khdays_shop_screen_wanted(video.one_screen); /* the shop's moogle turned to its menu on one screen */
        khdays_onescreen_note_pause(p); /* the touch controls answer a movie's pause in any layout */
        if (video.one_screen) {
            /* One screen: first the situation and its composition. A picture of the upper or lower screen is
             * made by the one-screen pass, as wide as the 3D list; "side by side" and "stacked" show the two
             * screens as they are. */
            const int wide = (int)SDL_lroundf(p->list3d.widen * W);
            khdays_onescreen_prepare(p, wide > W ? wide : W, &composition, &one);
            one_kind = composition.screens;
            SDL_zero(touch_composition);
            touch_composition.screens = composition.screens;
            touch_composition.shape_count =
                composition.shape_count < TOUCH_SHAPES_MAX ? composition.shape_count : TOUCH_SHAPES_MAX;
            SDL_memcpy(touch_shapes, composition.shapes, sizeof(KhdaysShape) * (size_t)touch_composition.shape_count);
            touch_composition.shapes = touch_shapes;
            picture = one_kind == KHDAYS_SCREENS_UPPER || one_kind == KHDAYS_SCREENS_LOWER;
            backdrop_moving = picture && composition.animated;
            settings_button_count = 0;
            for (int b = 0; picture && b < composition.button_count; ++b) {
                if (SDL_strcmp(composition.buttons[b].action, "open_settings") != 0) {
                    continue;
                }
                if (settings_button_count >= settings_button_room) {
                    const int room = settings_button_room != 0 ? 2 * settings_button_room : 4;
                    float *more = (float *)SDL_realloc(settings_buttons, (size_t)room * 4 * sizeof(float));
                    if (more == NULL) {
                        break;
                    }
                    settings_buttons = more;
                    settings_button_room = room;
                }
                SDL_memcpy(&settings_buttons[4 * settings_button_count++], composition.buttons[b].rect,
                           4 * sizeof(float));
            }
            button_picture_w = (float)composition.picture_w;
            button_picture_h = (float)composition.picture_h;
            button_ax = composition.backdrop_ax;
            button_ay = composition.backdrop_ay;
            button_fit = composition.backdrop_fit;
            if (picture && one_made && !khdays_onescreen_makes_picture(p)) {
                /* this VBlank's 3D is the other screen's: keep the previous picture */
                one_drawn = 1;
                port2d_drawn = 1;
                khdays_raster3d_use_list(NULL, NULL);
                return;
            }
        } else if (auto_on()) {
            khdays_onescreen_decide(p); /* the situation for Auto (one screen decides it in its prepare) */
        }
        if (p->situation.taken) {
            SDL_SetAtomicInt(&auto_mission, p->situation.mission);
        }
        if (page_covers && had_2d && !picture_due && port2d_mode == 1 && shot_count == 0) {
            /* hidden whole by a page of the port: the situation followed (above: the touch controls, the camp's
             * page), no picture made. The last one stays under the page, and is not of the frame before the next. */
            under_page = 1;
            port2d_drawn = had_2d;
            one_drawn = had_one;
            one_made = 0;
            still_ends = 0;
            khdays_gfx_render_forget_kept();
            khdays_raster3d_use_list(NULL, NULL);
            return;
        }
        /* A picture only (an HD backdrop with `hide3d all` and none of the DS's screens in it: the title).
         * An animated one is drawn as quads at the window's own pixels, whatever the scale (gpu_pieces.h); else
         * it is made at the smallest whole scale that covers the window, then shrunk to its pixels. The
         * antialiasing is for the 3D's edges, and neither the DS's 3D nor its 2D shows in it: at the
         * window's 5x times 4x antialiasing the Thor's card took a second a picture. */
        const int picture_only = picture && one.backdrop != NULL && one.hide3d_all && one.shape_count == 0;
        if (picture_only && !khdays_gfx_render_draws_quads(p, &one)) {
            n = (int)SDL_ceilf(shown_scale() - 0.01f);
            n = n < 1 ? 1 : n;
        }
        /* a mod's tiles are drawn at full resolution even without 3D, or they would come out blurred */
        const int hd_tiles = has_hd_tiles(p);
        khdays_raster3d_set_one_screen(picture);
        khdays_raster3d_set_hud_shapes(picture ? composition.shapes3d : NULL, picture ? composition.shape3d_count : 0);
        /* a screen blend's frame: engine A shows a VRAM bank, drawn from its 3D at this resolution too */
        const int blend_frame = khdays_gfx_render_capture_frame(p);
        const int can_raster = !picture_only && raster_ready && !(port2d_mode == 2 && n == 1 && columns_now() == W) &&
                               n != refused_scale && (p->wants & KHDAYS_WANT_3D) && (p->info[0].is3d || blend_frame);
        const int n2d = scale2d_for(0, n); /* engine A's (the upper setting's) */
        /* engine B's: its own setting, but where the one-screen picture shows the lower screen whole (a
         * tutorial's page, a menu's lower screen over the picture) the scale it is shown at -- at 2x under a
         * picture of 4x its text and frames came out soft (the Thor's defaults). KHDAYS_LOWER_WHOLE=0: its
         * setting everywhere, to compare */
        static int lower_whole = -1;
        if (lower_whole < 0) {
            const char *e = SDL_getenv("KHDAYS_LOWER_WHOLE");
            lower_whole = !(e != NULL && e[0] == '0');
        }
        const int n2d_shown =
            picture && lower_whole ? khdays_onescreen_lower_scale(one.shapes, one.shape_count, n2d) : 0;
        const int n2d_b = SDL_max(scale2d_for(1, n), n2d_shown);
        khdays_gpu_hd_next_frame(); /* (what the last picture drew may leave the card) */
        /* the 3D coarser than the 2D (an internal resolution below the window's): the HUD's polygons (the
         * command menu) drawn apart at the 2D's scale, as sharp as the rest of the HUD */
        khdays_raster3d_set_hud_apart(n2d > n);
        if (can_raster && n2d > n && !khdays_raster3d_rasterize_hud(p, n2d, video.texture_smoothing)) {
            static int told;
            if (!told) {
                told = 1;
                khdays_log("graphics: the HUD's 3D could not be drawn apart at %dx (%s): drawn with the rest", n2d,
                           SDL_GetError());
            }
            khdays_raster3d_set_hud_apart(0); /* drawn with the rest */
        }
        if (!card_logged && khdays_log_on()) {
            khdays_log("graphics: the picture goes through %s", card_line);
            card_logged = 1;
        }
        {
            static int last_apart = -1;
            const int apart = can_raster && n2d > n;
            if (apart != last_apart) {
                khdays_log("graphics: the 2D at %dx (the lower screen's at %dx), the 3D at %dx%s", n2d, n2d_b, n,
                           apart ? ", the HUD's 3D apart at the 2D's" : "");
                last_apart = apart;
            }
        }
        khdays_raster3d_set_fxaa(video.antialiasing > 1);
        const int raster = can_raster && khdays_raster3d_rasterize(p, n, video.texture_smoothing);
        /* shrunk to the size the window shows it at (smooth scaling: its own pixels; sharp: the DS's
         * pixels kept square, then stretched by whole pixels) */
        /* (sharp: no screen shrunk, whichever is the finer) */
        khdays_gfx_render_set_shown(video.smooth_scaling || picture_only ? shown_scale()
                                                                         : (float)SDL_max(SDL_max(n2d, n2d_b), n));
        khdays_gfx_render_set_smooth_3d(video.smooth_scaling);
        const int coarse = video.fast_2d == KHDAYS_FAST_2D_ON || (video.fast_2d == KHDAYS_FAST_2D_AUTO && fast_2d_auto);
        khdays_gfx_render_set_coarse_2d(coarse);
        khdays_gfx_render_set_cpu_2d(cpu_2d_auto);
        speed_drew(!video.one_screen                                                        ? "two screens"
                   : one_kind == KHDAYS_SCREENS_SIDE_BY_SIDE                                  ? "one screen, both side by side"
                   : one_kind == KHDAYS_SCREENS_UPPER || one_kind == KHDAYS_SCREENS_LOWER ? "one screen"
                                                                                              : "one screen, both stacked",
                   n2d, n2d_b, n, hd_tiles);
        khdays_gfx_render_set_savings(video.partial_2d, video.keep_screens);
        /* the text drawn apart (text_overlay.h): whose each marked element is, before anything composes them.
         * A picture the card reads back keeps them all: the 3D on both screens' capture, a screen blend's
         * frame, the 2D's check. (The package is the window's own until the next one; the marks taken off
         * stay off when it is drawn again.) */
        khdays_text_overlay_take((KhdaysFramePackage *)p, picture ? &one : NULL,
                                 !p->capture && !blend_frame && port2d_mode != 2);
        if (picture) {
            SDL_GPUTexture *c3d = NULL, *a3d = NULL;
            int raster_columns = one.columns;
            if (raster && khdays_raster3d_targets(&c3d, &a3d, &raster_columns)) {
                one.columns = raster_columns;
            }
            if (khdays_movie_hd_scene_paused()) {
                under_paused_video(&one);
            }
            /* at the DS's own size without 3D, but for a picture with a backdrop of its own (the
             * camp's Preferences page: an HD picture, no model) or a mod's tiles */
            const int scaled = raster || one.backdrop != NULL || hd_tiles || port2d_mode != 2;
            drawn = khdays_gfx_render_draw_one(p, scaled ? n2d : 1, scaled ? n2d_b : 1, n, raster, &one);
            if (drawn) {
                check_savings(p, scaled ? n2d : 1, scaled ? n2d_b : 1, n, raster, &one);
            }
            one_drawn = drawn;
            one_made = one_made || drawn;
            if (!drawn) {
                khdays_text_overlay_clear();
            }
            /* the room change's quad, in the list this picture was drawn from, when its 3D shows in it */
            find_wipe(raster && p->field_wipe && one_kind == KHDAYS_SCREENS_UPPER && p->upper == 0
                          ? (list != NULL ? list : &p->list3d)
                          : NULL);
            if (drawn) {
                if (wipe_next.on && !wipe.on) {
                    khdays_log("field wipe: the room change's quad found (%.0f-%.0f x %.0f-%.0f): the widescreen "
                               "beside it made black",
                               (double)wipe_next.x0, (double)wipe_next.x1, (double)wipe_next.y0, (double)wipe_next.y1);
                } else if (!wipe_next.on && wipe.on) {
                    khdays_log("field wipe: over");
                }
                wipe = wipe_next;
            }
        } else {
            const int scaled = raster || hd_tiles || port2d_mode != 2;
            drawn = khdays_gfx_render_draw(p, scaled ? n2d : 1, scaled ? n2d_b : 1, n, raster);
            if (drawn) {
                check_savings(p, scaled ? n2d : 1, scaled ? n2d_b : 1, n, raster, NULL);
                /* the room change's quad on two screens, the upper one engine A's (drawn wider or not) */
                find_wipe(raster && p->field_wipe && p->upper == 0 ? (list != NULL ? list : &p->list3d) : NULL);
                wipe = wipe_next;
            }
        }
        if (drawn) {
            picture_due = 0;
            port2d_drawn = 1;
            port2d_upper = p->upper;
            still_ends = khdays_gfx_render_still_ends();
            latest_drawn_by_card = raster;
            khdays_raster3d_use_list(NULL, NULL);
            if (port2d_mode == 2 && !blend_frame) { /* a screen blend's frame is not the DS's picture */
                if (raster) {
                    port2d_compare_hd(p, n);
                } else {
                    port2d_compare(p);
                }
            }
            hd = NULL;
            save_shots(p, first);
            if (first && profile) {
                count_frame(p, -1.0);
            }
            return;
        }
        fprintf(stderr, "host: the port's 2D could not draw frame %u: %s\n", p->frame, SDL_GetError());
        check_lost();
        if (device_lost) {
            return;
        }
    }
#if defined(__ANDROID__)
    if (!port2d_ready) {
        /* the 2D engines' screens (the port's 2D could not start on this device): the touch controls still follow
         * the situation, which the port's 2D decides when it draws */
        khdays_onescreen_note_pause(p);
        khdays_onescreen_decide(p);
    }
#endif
    memcpy(shown, p->screens[p->upper], sizeof(p->screens[0]));
    memcpy(shown + W * H, p->screens[!p->upper], sizeof(p->screens[0]));
    if (screens != NULL) {
        SDL_UpdateTexture(screens, NULL, shown, W * 4);
    }
    hd = NULL;
    scale = scale_now();
    if (!drawing_3d() || (p->wants & full) != full || !p->info[0].is3d || scale == refused_scale) {
        khdays_raster3d_use_list(NULL, NULL);
        if (first) {
            save_shots(p, 1); /* the 1x picture: no 3D this frame, or none was asked for */
            if (profile) {
                count_frame(p, -1.0);
            }
        }
        return;
    }
    start = SDL_GetPerformanceCounter();
    khdays_raster3d_set_fine(0);
    hd = khdays_raster3d_draw(p, scale, video.texture_smoothing) ? khdays_raster3d_texture(renderer) : NULL;
    if (hd == NULL) {
        check_lost();
        if (device_lost) {
            return;
        }
    }
    khdays_raster3d_use_list(NULL, NULL);
    latest_drawn_by_card = hd != NULL;
    if (profile && first) {
        count_frame(p, (double)(SDL_GetPerformanceCounter() - start) * 1000.0 / (double)SDL_GetPerformanceFrequency());
    }
    hd_upper = p->upper == 0;
    hd_columns = (int)SDL_lroundf(p->list3d.widen * W);
    if (hd == NULL) {
        char text[480];
        SDL_snprintf(text, sizeof(text), khdays_text(TXT_SCALE_REFUSED), scale, SDL_GetError());
        if (notice != NULL) {
            notice(text);
        }
        refused_scale = scale;
    } else {
        SDL_SetTextureScaleMode(hd, video.smooth_scaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    }
    if (first) {
        save_shots(p, 1);
    }
}

void khdays_present_screens(const uint32_t *upper_then_lower)
{
    memcpy(shown, upper_then_lower, sizeof(shown));
    if (screens != NULL) {
        SDL_UpdateTexture(screens, NULL, shown, W * 4);
    }
}

/* Read by the game thread (textures.c): two ints, each written in one go. */
static volatile int graphics_flags;

int khdays_host_graphics_flags(void)
{
    return graphics_flags;
}

void khdays_present_set_video(const KhdaysVideo *given)
{
    KhdaysVideo copy = *given;
    const KhdaysVideo *v = &copy;
#if defined(__ANDROID__)
    /* the lower screen on a display of its own: the DS's two screens, each where it belongs, unless
     * screens_second_display says one (one picture on the upper display); the title made as on one
     * screen either way (title_one) */
    given_video = *given;
    two_displays = khdays_bottom_attached();
    if (!two_displays) {
        title_one = 0;
    } else {
        copy.one_screen = given->one_screen_second || title_one;
    }
#endif
    if (auto_save_pending) {
        /* a pair kept here that the window has not taken yet stays (the settings given are older) */
        SDL_memcpy(copy.auto_upper, video.auto_upper, sizeof(copy.auto_upper));
        SDL_memcpy(copy.auto_lower, video.auto_lower, sizeof(copy.auto_lower));
        SDL_memcpy(copy.auto_fps, video.auto_fps, sizeof(copy.auto_fps));
        SDL_strlcpy(copy.auto_card, video.auto_card, sizeof(copy.auto_card));
    }
    graphics_flags =
        (v->hd_graphics ? KHDAYS_HOST_HD_GRAPHICS : 0) | (v->dump_graphics ? KHDAYS_HOST_DUMP_GRAPHICS : 0) |
        (v->movies == KHDAYS_MOVIES_DS ? KHDAYS_HOST_MOVIES_DS : 0) |
        (v->movies == KHDAYS_MOVIES_HD || v->movies == KHDAYS_MOVIES_HD_SMOOTH ? KHDAYS_HOST_MOVIES_HD : 0) |
        (v->movies == KHDAYS_MOVIES_HD_SMOOTH ? KHDAYS_HOST_MOVIES_SMOOTH : 0) |
        (v->one_screen ? KHDAYS_HOST_ONE_SCREEN : 0) |
        (v->culling ? 0 : KHDAYS_HOST_NO_CULLING);
    khdays_subtitles_set(v->subtitles);
    if (v->internal_resolution != video.internal_resolution) {
        refused_scale = 0; /* try the new choice */
    }
    if (auto_state != AUTO_IDLE &&
        (v->internal_resolution != video.internal_resolution || v->lower_resolution != video.lower_resolution ||
         v->one_screen != video.one_screen)) {
        auto_test_upper = auto_test_lower = 0;
        auto_state = AUTO_IDLE; /* chosen again: the test starts over when it can */
    }
    if (v->backend != video.backend && renderer != NULL) {
        backend_change = 1; /* the window remakes the renderer with it (khdays_present_lost) */
    }
    video = *v;
    picture_due = 1;
    khdays_composition_set_hud_size(video.hud_size);
    if (screens != NULL) {
        SDL_SetTextureScaleMode(screens, video.smooth_scaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
    }
    layout();
}

/* Whether a present waits for a free swapchain image (VSync) or hands its picture over at once, the newest
 * shown at the next refresh in place of one not shown yet (SDL's renderer: MAILBOX where the card has it,
 * no tearing). Waiting, the window's thread -- which also takes the keyboard's and the gamepads' events --
 * sat in SDL_RenderPresent for most of a refresh at the DS's pace: a press waited 12 ms on average to reach
 * the window, and a picture a refresh more to be presented (KHDAYS_TRACE_LATENCY, a 60 Hz screen). The
 * window keeps VSync for what it draws on its own time (the smooth pace, a movie, a moving backdrop):
 * without it those would be drawn as fast as the card goes. KHDAYS_VSYNC=always keeps it on throughout. */

void khdays_present_wait_for_refresh(int wait)
{
    static int always = -1;
    if (always < 0) {
        const char *v = SDL_getenv("KHDAYS_VSYNC");
        always = v != NULL && SDL_strcmp(v, "always") == 0;
    }
    wait = wait || always;
#ifdef __ANDROID__
    /* Android keeps VSync throughout: a change builds the swapchain anew, outside the surface's guard
     * (khdays_game_surface_frame_begin) and unknown to khdays_present_new_surface, and without VSync a
     * device with no MAILBOX tears. What it would gain there is not measured: KHDAYS_VSYNC=game leaves it
     * to the game's pictures as on the PC, for measuring. */
    {
        static int as_pc = -1;
        if (as_pc < 0) {
            const char *v = SDL_getenv("KHDAYS_VSYNC");
            as_pc = v != NULL && SDL_strcmp(v, "game") == 0;
        }
        wait = wait || !as_pc;
    }
#endif
    if (renderer != NULL && wait != vsync_now) {
        /* without VSync three frames in flight, three swapchain images (SDL makes as many, two at the least):
         * with two, where the picture goes to the screen without the compositor (a borderless window over
         * it: Windows' independent flip), each present waited for the other image to come off the screen --
         * 15 ms of each refresh on the window's thread, as with VSync (KHDAYS_TRACE_LATENCY: a press 87 ms
         * to the picture, 52 with three, as in a window). SDL builds the swapchain anew at each change. */
        if (device != NULL && !SDL_SetGPUAllowedFramesInFlight(device, wait ? 1 : 3)) {
            fprintf(stderr, "host: frames in flight: %s\n", SDL_GetError());
        }
        if (SDL_SetRenderVSync(renderer, wait ? 1 : 0)) {
            vsync_now = wait;
        }
    }
}

/* The logical presentation `w` x `h`, set when it changes. */
static void present_size(int w, int h)
{
    if (renderer != NULL && (w != presented_w || h != presented_h)) {
        SDL_SetRenderLogicalPresentation(renderer, w, h, SDL_LOGICAL_PRESENTATION_LETTERBOX);
        presented_w = w;
        presented_h = h;
    }
}

/* Black over the whole picture, `amount` of it (0 none, 1 all): a fade. */
static void darken(float amount)
{
    SDL_BlendMode mode;
    Uint8 r, g, b, a;
    if (amount <= 0.0f) {
        return;
    }
    SDL_GetRenderDrawBlendMode(renderer, &mode);
    SDL_GetRenderDrawColor(renderer, &r, &g, &b, &a);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, (Uint8)(SDL_min(amount, 1.0f) * 255.0f + 0.5f));
    SDL_RenderFillRect(renderer, NULL);
    SDL_SetRenderDrawBlendMode(renderer, mode);
    SDL_SetRenderDrawColor(renderer, r, g, b, a);
}

/* An HD video in a movie's place: its newest picture due, over the whole window, letterboxed; the last
 * one stays while the game finishes its movie. */
static void draw_hd_movie(void)
{
    KhdaysHdPicture p;
    if (khdays_hd_picture_begin(&p)) {
        if (hd_movie == NULL || p.width != hd_movie_w || p.height != hd_movie_h) {
            const SDL_PropertiesID props = SDL_CreateProperties();
            if (hd_movie != NULL) {
                SDL_DestroyTexture(hd_movie);
            }
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_NV12);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STREAMING);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, p.width);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, p.height);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER, SDL_COLORSPACE_BT709_LIMITED);
            hd_movie = SDL_CreateTextureWithProperties(renderer, props);
            SDL_DestroyProperties(props);
            hd_movie_w = p.width;
            hd_movie_h = p.height;
            if (hd_movie == NULL) {
                static int said;
                if (!said) {
                    said = 1;
                    fprintf(stderr, "host: no NV12 texture for the HD video: %s\n", SDL_GetError());
                    khdays_log("graphics: no NV12 texture for the HD video: %s", SDL_GetError());
                }
            } else {
                SDL_SetTextureScaleMode(hd_movie, SDL_SCALEMODE_LINEAR);
            }
        }
        if (hd_movie != NULL) {
            SDL_UpdateNVTexture(hd_movie, NULL, p.luma, p.pitch, p.chroma, p.pitch);
        }
        hd_movie_time = p.time;
        hd_movie_fps = p.fps;
        hd_movie_level = p.level;
        khdays_hd_picture_done();
    }
    if (hd_movie != NULL) {
        present_size(hd_movie_w, hd_movie_h);
        SDL_RenderTexture(renderer, hd_movie, NULL, NULL);
        if (khdays_subtitles_shown()) {
            /* [video] subtitle_size: 1 the theater's size, each step a quarter larger */
            const int subtitle_size = SDL_clamp(video.subtitle_size, 1, KHDAYS_SUBTITLE_SIZE_MAX);
            const float subtitle_scale = 1.0f + 0.25f * (float)(subtitle_size - 1);
            khdays_movie_subtitles_draw(renderer, hd_movie_time, hd_movie_fps, hd_movie_w, hd_movie_h, subtitle_scale);
        }
        darken(1.0f - hd_movie_level);
    }
}

/* The pause over a paused HD movie (runtime/movies/movie_hd.h): the video darkened as the DS darkens
 * under its pause, the panel centred over it at 4:3. */
static void draw_movie_pause(void)
{
    int selected, lit, language;
    SDL_Texture *panel;
    if (hd_movie == NULL || !khdays_movie_hd_movie_pause(&selected, &lit, &language)) {
        return;
    }
    darken(0.5f);
    panel = khdays_movie_pause_panel(renderer, language, selected, lit);
    if (panel != NULL) {
        const float h = (float)hd_movie_h, w = h * 4.0f / 3.0f;
        const SDL_FRect at = {((float)hd_movie_w - w) / 2.0f, 0.0f, w, h};
        SDL_SetTextureScaleMode(panel, video.smooth_scaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
        SDL_RenderTexture(renderer, panel, NULL, &at);
    }
}

int khdays_present_one_picture(void)
{
    return one_drawn && (one_kind == KHDAYS_SCREENS_UPPER || one_kind == KHDAYS_SCREENS_LOWER);
}

void khdays_present_port_screen(int covered)
{
    port_screen = covered;
}

#if !defined(__ANDROID__)
void khdays_present_lower_page(int (*draw)(SDL_Renderer *renderer, int width, int height))
{
    (void)draw; /* (no second display) */
}
#endif

/* The scale mode for texture `t` shown as `w` x `h` DS pixels: nearest when it already has the
 * window's pixels for them (shrunk to the size shown, gfx_render.c) -- drawn one to one, a filter
 * would only blur it -- else the setting's. */
static SDL_ScaleMode mode_for(SDL_Texture *t, float w, float h)
{
    float tw = 0.0f, th = 0.0f;
    const float s = shown_scale();
    if (SDL_GetTextureSize(t, &tw, &th) && SDL_fabsf(tw - w * s) <= 1.0f && SDL_fabsf(th - h * s) <= 1.0f) {
        return SDL_SCALEMODE_NEAREST;
    }
    return video.smooth_scaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
}

#if defined(__ANDROID__)
/* The lower screen on the second display (host/android/bottom_screen.h). Each frame it is scaled on the
 * card to the size it is shown at there and copied into a buffer the processor can read, without
 * waiting: a copy is shown when the card has finished it, a frame or two later. Waiting for the card
 * each frame (SDL_RenderReadPixels, as before) kept the card idle between frames and the game at
 * 45-50 fps. */
#define BOTTOM_SLOTS 3 /* copies on their way at once; a frame finding none free sends nothing */
typedef struct BottomSlot {
    SDL_GPUTexture *texture; /* the lower screen at the display's size */
    SDL_GPUTransferBuffer *buffer;
    SDL_GPUFence *fence;   /* while the copy is on its way */
    Uint64 order;          /* when it was sent */
    int rows_h, rows_row0; /* the lower screen's extra rows under it: their height there, their first DS row */
    int page_h;            /* the port's own picture instead (khdays_present_lower_page), this high; 0: no */
    int ready;             /* the card has finished it: not shown yet */
    const uint8_t *shown;  /* its memory, while the thread below shows it */
} BottomSlot;
static BottomSlot bottom_slots[BOTTOM_SLOTS];
static int bottom_w, bottom_h;
static Uint64 bottom_sent;
static SDL_Texture *page; /* the port's own picture for the lower display */
static int page_w, page_h;
static int page_on; /* it stands for the lower screen now */

static void page_release(void)
{
    if (page != NULL) {
        SDL_DestroyTexture(page);
        page = NULL;
    }
    page_w = page_h = page_on = 0;
}

/* A finished copy is shown by a thread of its own: an Adreno 610 gives the copy in memory that takes the CPU 20 ms to
 * read (1280 x 960), which every picture of the game waited for. It is read first, then shown from ordinary memory, so
 * that bottom_screen.c's lock, which this thread's calls take each picture, is held no longer than before. */
#define SHOWING_NONE 0
#define SHOWING 1
#define SHOWING_DONE 2
static struct {
    SDL_Thread *thread;
    SDL_Semaphore *go;
    SDL_AtomicInt state;
    BottomSlot *slot;
    int w, h;
    uint8_t *copy;
    size_t copy_bytes;
} showing;

static void bottom_show(const BottomSlot *s, const uint8_t *rgba, int w, int h)
{
    if (s->page_h > 0) {
        khdays_bottom_present_page(rgba, w, s->page_h, w * 4);
    } else {
        khdays_bottom_present(rgba, w, h, w * 4, s->rows_h, s->rows_row0);
    }
}

static int SDLCALL bottom_thread(void *data)
{
    (void)data;
    for (;;) {
        SDL_WaitSemaphore(showing.go);
        const BottomSlot *s = showing.slot;
        const size_t bytes = (size_t)showing.w * 4u * (size_t)(s->page_h > 0 ? s->page_h : showing.h + s->rows_h);
        if (bytes > showing.copy_bytes) {
            SDL_free(showing.copy);
            showing.copy = (uint8_t *)SDL_malloc(bytes);
            showing.copy_bytes = showing.copy != NULL ? bytes : 0;
        }
        if (showing.copy != NULL) {
            SDL_memcpy(showing.copy, s->shown, bytes);
        }
        bottom_show(s, showing.copy != NULL ? showing.copy : s->shown, showing.w, showing.h);
        SDL_SetAtomicInt(&showing.state, SHOWING_DONE);
    }
}

/* The copy the thread has shown given back; with `wait`, once it has. */
static void bottom_shown(int wait)
{
    while (wait && SDL_GetAtomicInt(&showing.state) == SHOWING) {
        SDL_Delay(1);
    }
    if (SDL_GetAtomicInt(&showing.state) == SHOWING_DONE) {
        SDL_UnmapGPUTransferBuffer(device, showing.slot->buffer);
        showing.slot->shown = NULL;
        showing.slot = NULL;
        SDL_SetAtomicInt(&showing.state, SHOWING_NONE);
    }
}

static void bottom_release(void)
{
    bottom_shown(1);
    for (int i = 0; i < BOTTOM_SLOTS; ++i) {
        BottomSlot *s = &bottom_slots[i];
        if (s->fence != NULL) {
            SDL_WaitForGPUFences(device, true, &s->fence, 1);
            SDL_ReleaseGPUFence(device, s->fence);
        }
        if (s->texture != NULL) {
            SDL_ReleaseGPUTexture(device, s->texture);
        }
        if (s->buffer != NULL) {
            SDL_ReleaseGPUTransferBuffer(device, s->buffer);
        }
        SDL_zero(*s);
    }
    bottom_w = bottom_h = 0;
}

/* Shows the newest copy the card has finished (the older finished ones are passed over). */
static void bottom_show_finished(void)
{
    BottomSlot *newest = NULL;
    for (int i = 0; i < BOTTOM_SLOTS; ++i) {
        BottomSlot *s = &bottom_slots[i];
        if (s->fence != NULL && SDL_QueryGPUFence(device, s->fence)) {
            /* (the fence is passed: this waits for nothing, and has SDL let go of what the finished commands
             * held -- khdays_present_unshown says why that cannot be left to the window's picture) */
            SDL_WaitForGPUFences(device, true, &s->fence, 1);
            SDL_ReleaseGPUFence(device, s->fence);
            s->fence = NULL;
            s->ready = 1;
        }
        if (s->ready && (newest == NULL || s->order > newest->order)) {
            newest = s;
        }
    }
    bottom_shown(0);
    for (int i = 0; i < BOTTOM_SLOTS; ++i) {
        bottom_slots[i].ready = bottom_slots[i].ready && &bottom_slots[i] == newest;
    }
    if (SDL_GetAtomicInt(&showing.state) != SHOWING_NONE) {
        return; /* the one before is being shown: the newest after it */
    }
    if (newest != NULL) {
        newest->ready = 0;
    }
    /* (a copy sent before the port's picture came or went is the other's: the display keeps what it has) */
    if (newest != NULL && (newest->page_h > 0) == page_on && (page_on || !port_screen)) {
        const uint8_t *rgba = (const uint8_t *)SDL_MapGPUTransferBuffer(device, newest->buffer, false);
        if (rgba == NULL) {
            return;
        }
        if (showing.go == NULL) {
            showing.go = SDL_CreateSemaphore(0);
        }
        if (showing.thread == NULL && showing.go != NULL) {
            showing.thread = SDL_CreateThread(bottom_thread, "lower display", NULL);
        }
        if (showing.thread != NULL) {
            newest->shown = rgba;
            showing.slot = newest;
            showing.w = bottom_w;
            showing.h = bottom_h;
            SDL_SetAtomicInt(&showing.state, SHOWING);
            SDL_SignalSemaphore(showing.go);
        } else {
            bottom_show(newest, rgba, bottom_w, bottom_h);
            SDL_UnmapGPUTransferBuffer(device, newest->buffer);
        }
    }
}

/* The room under the lower screen for its rows past the DS's (gfx_render.h KHDAYS_ROWS_MAX at its scale). */
static int bottom_rows_room(int h)
{
    return KHDAYS_ROWS_MAX * h / KHDAYS_FRAME_H;
}

static int bottom_make(int w, int h)
{
    bottom_release();
    for (int i = 0; i < BOTTOM_SLOTS; ++i) {
        SDL_GPUTextureCreateInfo t;
        SDL_GPUTransferBufferCreateInfo b;
        SDL_zero(t);
        t.type = SDL_GPU_TEXTURETYPE_2D;
        t.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        t.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        t.width = (Uint32)w;
        t.height = (Uint32)(h + bottom_rows_room(h)); /* and the rows past the DS's, under it */
        t.layer_count_or_depth = 1;
        t.num_levels = 1;
        SDL_zero(b);
        b.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        b.size = (Uint32)(w * (h + bottom_rows_room(h)) * 4);
        bottom_slots[i].texture = SDL_CreateGPUTexture(device, &t);
        bottom_slots[i].buffer = SDL_CreateGPUTransferBuffer(device, &b);
        if (bottom_slots[i].texture == NULL || bottom_slots[i].buffer == NULL) {
            bottom_release();
            return 0;
        }
    }
    bottom_w = w;
    bottom_h = h;
    return 1;
}

/* Presents the port's 2D may miss (its picture then the game thread's) with the lower screen's extra rows still asked
 * for: the next one it draws composes them, rather than none and the field's map box its edge rows again. */
#define ROWS_KEPT_PRESENTS 2

static void send_bottom(SDL_Texture *lower, const SDL_FRect *from)
{
    static int undrawn; /* presents since the port's 2D last drew */
    int rows_on;
    SDL_GPUTexture *source = (SDL_GPUTexture *)SDL_GetPointerProperty(SDL_GetTextureProperties(lower),
                                                                      SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, NULL);
    BottomSlot *slot = NULL;
    SDL_GPUCommandBuffer *cmd;
    SDL_GPUTexture *rows;
    int w = 0, h = 0, rows_row0 = 0, rows_count = 0, rows_scale = 0;
    if (source == NULL || from->w <= 0.0f || from->h <= 0.0f || !khdays_bottom_fit_size(&w, &h) || w <= 0 || h <= 0) {
        return;
    }
    if ((w != bottom_w || h != bottom_h) && !bottom_make(w, h)) {
        return;
    }
    khdays_bottom_set_fullscreen(video.second_screen_aspect == KHDAYS_SECOND_SCREEN_FULLSCREEN);
    undrawn = port2d_drawn ? 0 : undrawn <= ROWS_KEPT_PRESENTS ? undrawn + 1 : undrawn;
    rows_on = undrawn <= ROWS_KEPT_PRESENTS;
    {
        /* the rows past the DS's the laid-out screen wants, composed from the next frame on */
        int row0 = 0, count = 0;
        uint32_t off = 0;
        khdays_bottom_wanted_rows(&row0, &count, &off);
        khdays_gfx_render_set_lower_rows(row0, rows_on ? count : 0, off);
        khdays_ui_text_lower_rows(rows_on ? count : 0);
        khdays_minimap_beyond_lower_rows(row0, rows_on ? count : 0, off);
    }
    bottom_show_finished();
    if (page_on) {
        source = (SDL_GPUTexture *)SDL_GetPointerProperty(SDL_GetTextureProperties(page),
                                                          SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, NULL);
        if (source == NULL || page_w != w || page_h > h + bottom_rows_room(h)) {
            return; /* (the display changed its size: the next picture is drawn at it) */
        }
    } else if (port_screen) {
        /* the port's screen on the upper display stands for the game's lower one under it: the lower
         * display shows the mark rather than the page that screen replaces */
        bottom_shown(1); /* (a picture still on its way would cover it) */
        khdays_bottom_present_mark();
        return;
    }
    for (int i = 0; i < BOTTOM_SLOTS && slot == NULL; ++i) {
        slot = bottom_slots[i].fence == NULL && !bottom_slots[i].ready && bottom_slots[i].shown == NULL ? &bottom_slots[i]
                                                                                                         : NULL;
    }
    if (slot == NULL || (cmd = SDL_AcquireGPUCommandBuffer(device)) == NULL) {
        return;
    }
    {
        SDL_GPUBlitInfo blit;
        SDL_GPUCopyPass *copy;
        SDL_GPUTextureRegion region;
        SDL_GPUTextureTransferInfo to;
        SDL_zero(blit);
        slot->page_h = page_on ? page_h : 0;
        blit.source.texture = source;
        blit.source.x = page_on ? 0 : (Uint32)from->x;
        blit.source.y = page_on ? 0 : (Uint32)from->y;
        blit.source.w = page_on ? (Uint32)page_w : (Uint32)from->w;
        blit.source.h = page_on ? (Uint32)page_h : (Uint32)from->h;
        blit.destination.texture = slot->texture;
        blit.destination.w = (Uint32)w;
        blit.destination.h = page_on ? (Uint32)page_h : (Uint32)h;
        blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
        blit.filter = video.smooth_scaling ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        SDL_BlitGPUTexture(cmd, &blit);
        slot->rows_h = 0;
        rows = port2d_drawn && !page_on ? khdays_gfx_render_lower_rows(&rows_row0, &rows_count, &rows_scale) : NULL;
        if (rows != NULL && rows_count > 0) {
            /* the rows past the DS's, at the same scale, under the screen */
            blit.source.texture = rows;
            blit.source.x = 0;
            blit.source.y = 0;
            blit.source.w = (Uint32)(KHDAYS_FRAME_W * rows_scale);
            blit.source.h = (Uint32)(rows_count * rows_scale);
            blit.destination.y = (Uint32)h;
            blit.destination.h = (Uint32)(rows_count * h / KHDAYS_FRAME_H);
            SDL_BlitGPUTexture(cmd, &blit);
            slot->rows_h = (int)blit.destination.h;
            slot->rows_row0 = rows_row0;
        }
        copy = SDL_BeginGPUCopyPass(cmd);
        SDL_zero(region);
        SDL_zero(to);
        region.texture = slot->texture;
        region.w = (Uint32)w;
        region.h = page_on ? (Uint32)page_h : (Uint32)(h + slot->rows_h);
        region.d = 1;
        to.transfer_buffer = slot->buffer;
        SDL_DownloadFromGPUTexture(copy, &region, &to);
        SDL_EndGPUCopyPass(copy);
    }
    slot->fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    slot->order = ++bottom_sent;
}

/* The picture is drawn into a texture of the window's renderer after the port's screens, and copied to the
 * display from the next picture on (send_bottom runs before them), as late as the lower screen's. */
void khdays_present_lower_page(int (*draw)(SDL_Renderer *renderer, int width, int height))
{
    int w = 0, h = 0, drew;
    if (draw == NULL || renderer == NULL || !two_displays || video.one_screen || !khdays_bottom_page_size(&w, &h)) {
        page_on = 0;
        return;
    }
    if (h > w * KHDAYS_FRAME_H / KHDAYS_FRAME_W + bottom_rows_room(w * KHDAYS_FRAME_H / KHDAYS_FRAME_W)) {
        /* a display taller yet (a phone upright): as tall as a copy has room for, black above and below */
        h = w * KHDAYS_FRAME_H / KHDAYS_FRAME_W + bottom_rows_room(w * KHDAYS_FRAME_H / KHDAYS_FRAME_W);
    }
    if (page == NULL || page_w != w || page_h != h) {
        page_release();
        page = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w, h);
        if (page == NULL) {
            return;
        }
        page_w = w;
        page_h = h;
    }
    if (!SDL_SetRenderTarget(renderer, page)) {
        page_on = 0;
        return;
    }
    drew = draw(renderer, w, h);
    SDL_SetRenderTarget(renderer, NULL);
    page_on = drew != 0;
}

/* With the lower screen on the second display: the window shows the upper screen alone, as wide as it
 * was drawn. Returns 0 when there is nothing to show that way yet. */
static int draw_two_displays(void)
{
    SDL_Texture *upper, *lower;
    SDL_FRect upper_from, lower_from;
    float wu;
    if (port2d_drawn) {
        int cu = 0, cl = 0;
        float pw = 0.0f, ph = 0.0f;
        upper = screen_texture(port2d_upper, &cu);
        lower = screen_texture(!port2d_upper, &cl);
        if (upper == NULL || lower == NULL) {
            return 0;
        }
        SDL_GetTextureSize(upper, &pw, &ph);
        upper_from = (SDL_FRect){0.0f, 0.0f, pw, ph};
        lower_from = ds_columns(lower, cl);
        wu = (float)cu;
        if (video.one_screen && cu > W) {
            /* a screen one picture does not make, with screens_second_display on one: the upper screen's
             * own 256 columns (engine A drawn wider for one picture fills its extra ones with its backdrop) */
            upper_from = ds_columns(upper, cu);
            wu = W;
        }
    } else if (screens != NULL) {
        upper = lower = screens;
        upper_from = (SDL_FRect){0.0f, 0.0f, W, H};
        lower_from = (SDL_FRect){0.0f, H, W, H};
        wu = W;
    } else {
        return 0;
    }
    present_size((int)wu, H);
    {
        const SDL_FRect at = {0.0f, 0.0f, wu, H};
        SDL_SetTextureScaleMode(upper, mode_for(upper, wu, H));
        SDL_RenderTexture(renderer, upper, &upper_from, &at);
        if (wipe.on && wu > W) {
            draw_wipe(&at, &at); /* the room change on a wider upper screen: black beside it too */
        }
    }
    if (hd != NULL && hd_upper) {
        const SDL_FRect place = {(wu - (float)hd_columns) / 2, 0.0f, (float)hd_columns, H};
        SDL_RenderTexture(renderer, hd, NULL, &place);
    }
    send_bottom(lower, &lower_from);
    return 1;
}
#endif

/* A screen's place as an SDL rectangle. */
static SDL_FRect at_place(KhdaysScreenPlace p)
{
    const SDL_FRect r = {p.x, p.y, p.w, p.h};
    return r;
}

void khdays_present_draw(void)
{
    const int beside = side_by_side();
    KhdaysScreenPlace lower_place = {0.0f, 0.0f, 0.0f, 0.0f}; /* the two screens' lower one, where drawn */
    if (device_lost) {
        return;
    }
    /* asked once: the game's thread can end the video at any moment */
    const int covered = video_covers();
    if (under_video && latest != NULL && !covered) {
        present(latest, 1); /* the video is over, or its pause opened: the screens as they are now */
        if (device_lost) {
            return;
        }
    }
    fps_count();
    speed_count();
    auto_tick();
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    /* the game's pause over a scene's paused video: on one screen its panel over the video's picture
     * (under_paused_video), on two the game's screens as they are (the panel is engine A's 2D, over the
     * scene's 3D: no picture of it apart) */
    const int paused = khdays_movie_hd_scene_paused();
    if (covered) {
        draw_hd_movie();
        draw_movie_pause();
        return;
    }
    if (hd_movie != NULL && !paused) {
        SDL_DestroyTexture(hd_movie); /* the video is over */
        hd_movie = NULL;
        khdays_movie_subtitles_release();
    }
#if defined(__ANDROID__)
    if (khdays_bottom_attached() != two_displays) {
        khdays_present_set_video(&given_video); /* the second display came or went */
    }
    if (two_displays && video.one_screen && one_drawn) {
        bottom_shown(1); /* (a picture still on its way would cover it) */
        khdays_bottom_present_mark(); /* the HD title on the upper display (below), the lower one its logo */
    } else if (two_displays && draw_two_displays()) {
        return;
    }
#endif
    if (one_drawn) {
        /* the one picture, as wide as it was made, in the middle; nothing touched */
        int made = 0;
        SDL_Texture *picture = khdays_gfx_render_picture(renderer, &made);
        present_size(columns, H);
        if (picture != NULL) {
            const SDL_FRect at = {((float)columns - (float)made) / 2, 0, (float)made, H};
            one_at_x = at.x;
            one_at_w = at.w;
            SDL_SetTextureScaleMode(picture, mode_for(picture, at.w, at.h));
            SDL_RenderTexture(renderer, picture, NULL, &at);
            khdays_text_overlay_draw(renderer, at.x);
            if (wipe.on) {
                const SDL_FRect whole = {0.0f, 0.0f, (float)columns, H};
                draw_wipe(&at, &whole);
            }
        }
    } else if (port2d_drawn && video.one_screen && one_kind == KHDAYS_SCREENS_SIDE_BY_SIDE) {
        /* Both screens whole, side by side, each as the DS's 256 columns, touching: the upper on the left,
         * the lower at its right. Engine A drawn wider keeps only its middle 256 (its extra columns showed
         * as a band between the two). */
        int wu = 0, wl = 0;
        SDL_Texture *upper = screen_texture(port2d_upper, &wu);
        SDL_Texture *lower = screen_texture(!port2d_upper, &wl);
        present_size(2 * W, H);
        if (upper != NULL && lower != NULL) {
            const SDL_ScaleMode mode = video.smooth_scaling ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
            const SDL_FRect upper_from = ds_columns(upper, wu), lower_from = ds_columns(lower, wl);
            const SDL_FRect upper_at = {0, 0, W, H}, lower_at = {W, 0, W, H};
            SDL_SetTextureScaleMode(upper, mode);
            SDL_SetTextureScaleMode(lower, mode);
            SDL_RenderTexture(renderer, upper, &upper_from, &upper_at);
            SDL_RenderTexture(renderer, lower, &lower_from, &lower_at);
        }
    } else if (port2d_drawn) {
        /* the two-screen picture, stacked or side by side (two_screens.h). Set each frame, as every picture
         * sets its own: an HD video left its size behind (seen: after hd818's 1280 x 720, the two screens
         * letterboxed into it at 0.4 of their size) */
        int cu = 0, cl = 0;
        SDL_Texture *upper = screen_texture(port2d_upper, &cu);
        SDL_Texture *lower = screen_texture(!port2d_upper, &cl);
        const KhdaysTwoScreensLayout two = khdays_two_screens_layout(beside, columns, (float)cu, (float)cl);
        const SDL_FRect upper_at = at_place(two.upper), lower_at = at_place(two.lower);
        present_size(two.width, two.height);
        lower_place = two.lower;
        if (upper != NULL && lower != NULL) {
            /* stacked: each as wide as it was drawn; side by side: its DS's 256 columns */
            const SDL_FRect upper_from = ds_columns(upper, beside ? cu : W),
                            lower_from = ds_columns(lower, beside ? cl : W);
            SDL_SetTextureScaleMode(upper, mode_for(upper, upper_at.w, H));
            SDL_SetTextureScaleMode(lower, mode_for(lower, lower_at.w, H));
            SDL_RenderTexture(renderer, upper, &upper_from, &upper_at);
            SDL_RenderTexture(renderer, lower, &lower_from, &lower_at);
            if (wipe.on && !beside && cu > W) {
                draw_wipe(&upper_at, &upper_at); /* stacked, the upper screen wider: as on one screen */
            }
        }
    } else if (screens != NULL) {
        /* the 1x screens, the DS's 256 columns of each */
        const KhdaysTwoScreensLayout two = khdays_two_screens_layout(beside, columns, W, W);
        const SDL_FRect upper = {0, 0, W, H}, lower = {0, H, W, H};
        const SDL_FRect upper_at = at_place(two.upper), lower_at = at_place(two.lower);
        present_size(two.width, two.height);
        lower_place = two.lower;
        SDL_RenderTexture(renderer, screens, &upper, &upper_at);
        SDL_RenderTexture(renderer, screens, &lower, &lower_at);
    }
    if (hd != NULL) {
        /* engine A drawn again, as wide as its list was made, on its screen's place (side by side its DS's
         * 256 columns) */
        const KhdaysTwoScreensLayout two =
            khdays_two_screens_layout(beside, columns, (float)hd_columns, (float)hd_columns);
        const SDL_FRect place = at_place(hd_upper ? two.upper : two.lower);
        const SDL_FRect from = ds_columns(hd, beside ? hd_columns : W);
        SDL_RenderTexture(renderer, hd, &from, &place);
    }
    if (lower_place.w > 0.0f) {
        /* the game's own character select on the mods' characters' pages, over its lower screen's DS columns */
        khdays_ds_select_pages_draw(renderer, lower_place.x + (lower_place.w - (float)W) / 2.0f, lower_place.y, 1.0f,
                                    1.0f);
    }
    /* around a scene's videos the game goes down to black and comes up from it */
    darken(1.0f - khdays_movie_hd_game_level());
}

int khdays_present_page_covers(int covers)
{
#if defined(__ANDROID__)
    if (two_displays && !video.one_screen && !page_on && !port_screen) {
        covers = 0; /* the game's lower screen shows on the other display */
    }
#endif
    page_covers = covers;
    if (covers || !under_page || latest == NULL || device_lost) {
        return 0;
    }
    present(latest, 1); /* the page is gone: the game's screens as they are now */
    khdays_present_draw();
    return 1;
}

void khdays_present_unshown(const char *why)
{
    static Uint64 said_at;
    const Uint64 now = SDL_GetTicks();
    if (device == NULL || device_lost) {
        return;
    }
    SDL_WaitForGPUIdle(device);
    if (said_at == 0 || now - said_at >= UNSHOWN_SAID_EVERY_MS) {
        said_at = now != 0 ? now : 1;
        khdays_log("graphics: no picture reaches the window (%s): what the card has finished is let go without one",
                   why);
    }
}

int khdays_present_new_surface(void)
{
    static int tries; /* a surface with no size yet: claimed again at the next turns of the loop */
    if (device == NULL || window == NULL) {
        return 1;
    }
    /* the swapchain let go with its surface, in that order, and made on the new one: SDL's renderer
     * draws into a picture of its own and copies it to the swapchain's, so it carries on as it was */
    SDL_WaitForGPUIdle(device);
    SDL_ReleaseWindowFromGPUDevice(device, window);
    if (!SDL_ClaimWindowForGPUDevice(device, window)) {
        fprintf(stderr, "host: no swapchain on the window's new surface (%s); making the renderer again\n",
                SDL_GetError());
        tries = 0;
        device_lost = 1; /* the window makes everything again (khdays_present_lost) */
        return 1;
    }
    if (SDL_GetGPUSwapchainTextureFormat(device, window) == SDL_GPU_TEXTUREFORMAT_INVALID) {
        /* SDL says the window is claimed when the surface has no size yet, but keeps no swapchain */
        if (++tries < NEW_SURFACE_TRIES) {
            return 0;
        }
        fprintf(stderr, "host: the window's new surface never took a swapchain; making the renderer again\n");
        tries = 0;
        device_lost = 1;
        return 1;
    }
    tries = 0;
    if (!SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                       SDL_GPU_PRESENTMODE_VSYNC)) { /* as SDL_SetRenderVSync(renderer, 1) */
        fprintf(stderr, "host: the new swapchain keeps SDL's present mode: %s\n", SDL_GetError());
    }
    fprintf(stderr, "host: the window's surface came again; its swapchain made again\n");
    return 1;
}

SDL_Renderer *khdays_present_event(const SDL_Event *event, int *renewed)
{
    *renewed = 0;
    if (event->type == SDL_EVENT_RENDER_DEVICE_RESET) {
        /* the textures are gone: the picture is uploaded again (an HD video's
         * with its next picture) */
        if (screens != NULL) {
            SDL_DestroyTexture(screens);
        }
        if (hd_movie != NULL) {
            SDL_DestroyTexture(hd_movie);
            hd_movie = NULL;
        }
        make_texture();
        *renewed = 1;
    } else if (event->type == SDL_EVENT_RENDER_DEVICE_LOST) {
        /* a driver reset, or a laptop switching graphics cards: a new device (or SDL's own renderer), the
         * game carrying on. Lost twice at the same internal resolution above 1, that resolution is refused
         * for the session (said on the settings menu). */
        const int at = scale_now();
        const int lost = device_lost || !backend_change; /* SDL's event, or the port noticed it */
        fprintf(stderr, lost ? "host: the graphics device was lost; making the renderer again\n"
                             : "host: another graphics API chosen; making the renderer again\n");
        if (lost) {
            lost_times = at == lost_scale ? lost_times + 1 : 1;
            lost_scale = at;
        }
        backend_change = 0;
        if (lost && lost_times >= 2 && at > 1) {
            char text[480];
            SDL_snprintf(text, sizeof(text), khdays_text(TXT_SCALE_REFUSED), at,
                         "the graphics card stopped answering twice");
            if (notice != NULL) {
                notice(text);
            }
            khdays_log("graphics: internal resolution %d refused for the session (the card stopped answering twice)",
                       at);
            refused_scale = at;
        }
        device_lost = 0;
        destroy();
        if (!make_renderer()) {
            fprintf(stderr, "host: no renderer after the device was lost: %s\n", SDL_GetError());
        }
        *renewed = 1;
    }
    return renderer;
}
