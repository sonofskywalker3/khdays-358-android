/* The CPU's composition of the 2D over several threads (cpu_2d.h). */
#include "cpu_2d.h"
#include "../../runtime/display/frame_package.h"

#include <SDL3/SDL.h>

#define WORKERS_MOST 3      /* besides the window's own thread; the game's and the sound's go on beside them */
#define ROWS_AT_ONCE 4      /* a thread takes this many rows at a time */
#define PLACES_AT_FIRST 4096 /* DS pixels with a record for each place, before there is room for more */

static struct {
    uint32_t *data;
    size_t bytes;
    int places; /* the most DS pixels so many places' records were made for */
} made[2];

static SDL_Thread *workers[WORKERS_MOST];
static SDL_Semaphore *start, *done;
static int worker_count = -1; /* -1: not started */
static SDL_AtomicInt stopping, next_row, failed, taken;
static const KhdaysRecordsJob *now;
static int taken_most;
static float last_ms;

static int take(void *user, int n)
{
    const int at = SDL_AddAtomicInt(&taken, n);
    (void)user;
    return at + n <= taken_most ? at : -1; /* (the count goes on, to say the room it needs) */
}

static void rows(void)
{
    int from;
    while ((from = SDL_AddAtomicInt(&next_row, ROWS_AT_ONCE)) < KHDAYS_FRAME_H) {
        for (int row = from; row < from + ROWS_AT_ONCE && row < KHDAYS_FRAME_H; ++row) {
            if (!khdays_gfx_records_row(now, row)) {
                SDL_SetAtomicInt(&failed, 1);
            }
        }
    }
}

static int SDLCALL worker(void *data)
{
    (void)data;
    for (;;) {
        SDL_WaitSemaphore(start);
        if (SDL_GetAtomicInt(&stopping)) {
            return 0;
        }
        rows();
        SDL_SignalSemaphore(done);
    }
}

static void start_workers(void)
{
    const int want = SDL_clamp(SDL_GetNumLogicalCPUCores() - 2, 0, WORKERS_MOST);
    worker_count = 0;
    SDL_SetAtomicInt(&stopping, 0);
    start = SDL_CreateSemaphore(0);
    done = SDL_CreateSemaphore(0);
    while (start != NULL && done != NULL && worker_count < want) {
        workers[worker_count] = SDL_CreateThread(worker, "2D", NULL);
        if (workers[worker_count] == NULL) {
            break; /* as many as there are */
        }
        ++worker_count;
    }
}

static void run(const KhdaysRecordsJob *job)
{
    now = job;
    khdays_gfx_records_begin(job);
    SDL_SetAtomicInt(&failed, 0);
    SDL_SetAtomicInt(&next_row, 0);
    for (int i = 0; i < worker_count; ++i) {
        SDL_SignalSemaphore(start);
    }
    rows();
    for (int i = 0; i < worker_count; ++i) {
        SDL_WaitSemaphore(done);
    }
}

static int room(int e, size_t bytes)
{
    if (bytes > made[e].bytes) {
        uint32_t *const grown = (uint32_t *)SDL_realloc(made[e].data, bytes);
        if (grown == NULL) {
            return 0;
        }
        SDL_memset((uint8_t *)grown + made[e].bytes, 0, bytes - made[e].bytes);
        made[e].data = grown;
        made[e].bytes = bytes;
    }
    return 1;
}

const uint32_t *khdays_cpu_2d_compose(int e, KhdaysRecordsJob *job, size_t *bytes)
{
    const Uint64 began = SDL_GetTicksNS();
    const size_t dots = (size_t)job->columns * KHDAYS_FRAME_H, each = (size_t)job->scale * (size_t)job->scale;
    if (worker_count < 0) {
        start_workers();
    }
    job->take = take;
    job->user = NULL;
    if (!khdays_gfx_records_need_3d(job->desc)) {
        *bytes = dots * each * 4u;
        if (!room(e, *bytes)) {
            return NULL;
        }
        job->picture = made[e].data;
        job->records = NULL;
        run(job);
    } else {
        const size_t record = KHDAYS_RECORD_WORDS * 4u;
        made[e].places = made[e].places == 0 ? PLACES_AT_FIRST : made[e].places;
        for (int again = 0; again < 2; ++again) {
            if (!room(e, (dots + (size_t)made[e].places * each) * record)) {
                return NULL;
            }
            job->picture = NULL;
            job->records = made[e].data;
            taken_most = (int)(dots + (size_t)made[e].places * each);
            SDL_SetAtomicInt(&taken, (int)dots);
            run(job);
            if (SDL_GetAtomicInt(&taken) <= taken_most) {
                break;
            }
            /* more of them than there was room for: again, with room for every DS pixel of the screen at most */
            made[e].places =
                (int)SDL_min(dots, ((size_t)SDL_GetAtomicInt(&taken) - dots) / each + PLACES_AT_FIRST);
        }
        *bytes = (size_t)SDL_min(SDL_GetAtomicInt(&taken), taken_most) * record;
    }
    last_ms = (float)(SDL_GetTicksNS() - began) / 1e6f;
    return SDL_GetAtomicInt(&failed) ? NULL : made[e].data;
}

float khdays_cpu_2d_ms(void)
{
    return last_ms;
}

void khdays_cpu_2d_close(void)
{
    SDL_SetAtomicInt(&stopping, 1);
    for (int i = 0; i < worker_count; ++i) {
        SDL_SignalSemaphore(start);
    }
    for (int i = 0; i < worker_count; ++i) {
        SDL_WaitThread(workers[i], NULL);
    }
    worker_count = -1;
    SDL_DestroySemaphore(start);
    SDL_DestroySemaphore(done);
    start = done = NULL;
    for (int e = 0; e < 2; ++e) {
        SDL_free(made[e].data);
        SDL_zero(made[e]);
    }
}
