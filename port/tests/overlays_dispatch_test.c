/* A call through an address several enemy overlays share on the DS (prepare.py's thunks) runs the
 * running class that has a function there. Pete's capture (Ov016_FollowerComplete) calls 020cc5a8, ov233's or
 * ov291's completion hook by the class loaded; the lookup stopped the game when the function list
 * held the hooks at their moved places only and the shared address -- the one the call holds --
 * answered nothing. The port runs several classes of one DS column at once: one loaded since without
 * a function there does not hide the hook, and an earlier class that is only left does not answer. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int failures;

/* The overlays' bookkeeping (runtime/core/overlays.c). */
void khdays_overlay_started(int id);
void khdays_overlay_ended(int id);
void *khdays_native_at(unsigned address);
int khdays_overlay_function_at(unsigned address, int *module);

#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("overlays_dispatch_test:%d failed: %s\n", __LINE__, #c);                                            \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

/* The functions the classes have at the shared address (the column's completion hook slot). */
static void ov114_on_hit(void) {}
static void ov233_hook(void) {}
static void ov291_hook(void) {}
static void ov302_own(void) {}

unsigned char *khdays_window;
static unsigned char window_bytes[0x1000];

/* The ROM's overlay table as rom.cpp serves it: the enemies' rows at their moved places
 * (enemy_overlays.h), three classes in the one DS column at 020cbf20. */
enum { ENTRIES = 303, TABLE_AT = 0x1000 };
static unsigned char table[ENTRIES * 32];

static void put(unsigned at, unsigned value)
{
    memcpy(table + at, &value, sizeof(value));
}

const unsigned char *khdays_rom_header(void)
{
    static unsigned char header[0x58];
    const unsigned at = TABLE_AT, size = (unsigned)sizeof(table);
    memcpy(header + 0x50, &at, 4);
    memcpy(header + 0x54, &size, 4);
    return header;
}

void khdays_rom_read(unsigned offset, unsigned char *destination, unsigned size)
{
    memcpy(destination, table + (offset - TABLE_AT), size);
}

unsigned khdays_rom_overlay_home(int id)
{
    /* the column on the DS; 0 for anything not moved (like rom.cpp's, by overlay id) */
    return (id == 114 || id == 233 || id == 291 || id == 301) ? 0x020cbf20u : 0;
}

static int moved; /* times the references found were dropped (window.c's cache) */
void khdays_function_references_moved(void)
{
    ++moved;
}

unsigned khdays_events_vblank_count(void)
{
    return 0;
}

void khdays_log(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    putchar('\n');
}

typedef struct {
    unsigned address;
    int module;
    unsigned size;
    void (*native)(void);
} KhdaysDsFunction;

/* The function list the fixed prepare.py writes: each hook at its moved place and at the shared
 * address the calls hold (prepare.py's shared_function_rows), ov114's a normal one. */
const KhdaysDsFunction khdays_ds_functions[] = {
    {0x020cc490, 302, 0x20, ov302_own},
    {0x020cc5a8, 233, 0x3c, ov233_hook},
    {0x020cc5a8, 291, 0x4c, ov291_hook},
    {0x09000570, 114, 0x1fc, ov114_on_hit},
    {0x09770688, 233, 0x3c, ov233_hook},
    {0x09b10688, 291, 0x4c, ov291_hook},
};
const unsigned khdays_ds_function_count = sizeof(khdays_ds_functions) / sizeof(khdays_ds_functions[0]);

static void row(unsigned at, unsigned id, unsigned start, unsigned size)
{
    put(at + 0, id);
    put(at + 4, start);
    put(at + 8, size);
    put(at + 12, 0);
}

int main(void)
{
    khdays_window = window_bytes;
    row(114 * 32, 114, 0x09000000, 0x1e94); /* the first mission's class, its hook somewhere else */
    row(233 * 32, 233, 0x09770000, 0x1200);
    row(291 * 32, 291, 0x09b10000, 0x1720);
    row(301 * 32, 301, 0x09bb0000, 0x860); /* covers the hook's address, no function there */
    row(302 * 32, 302, 0x020cbf20, 0x840); /* stays at its DS address, in the same column */

    khdays_overlay_started(114);
    khdays_overlay_ended(114); /* the mission ended: its code stays its own, loaded kept */
    khdays_overlay_started(291);

    /* Pete's capture: Ov016_FollowerComplete's call through 020cc5a8 finds the class loaded
     * there last (ov291), not the earlier one still marked loaded (ov114) */
    CHECK(khdays_native_at(0x020cc5a8) == (void *)ov291_hook);
    CHECK(khdays_native_at(0x020cc5a9) == (void *)ov291_hook); /* a function reference's bit 0 */
    CHECK(khdays_native_at(0x09b10688) == (void *)ov291_hook); /* the moved place answers too */

    /* a call into the column's interior names no function of the class loaded there last: no
     * other class's function runs in its place (ov114's ov114_on_hit is at that offset) */
    CHECK(khdays_native_at(0x020cc490) == NULL);

    /* a class without a function there, loaded since, does not hide a running one's */
    khdays_overlay_started(301);
    CHECK(khdays_native_at(0x020cc5a8) == (void *)ov291_hook);

    /* of two running classes with a hook there, the one loaded last; once it is unloaded, the one still running, and
     * the references found before are dropped */
    khdays_overlay_started(233);
    CHECK(khdays_native_at(0x020cc5a8) == (void *)ov233_hook);
    {
        const int before = moved;
        khdays_overlay_ended(233);
        CHECK(moved == before + 1);
    }
    CHECK(khdays_native_at(0x020cc5a8) == (void *)ov291_hook);

    /* an overlay that is not moved keeps its own functions, whatever classes are loaded after it */
    khdays_overlay_started(302);
    khdays_overlay_started(114);
    CHECK(khdays_native_at(0x020cc490) == (void *)ov302_own);
    khdays_overlay_ended(302);
    khdays_overlay_ended(301);
    khdays_overlay_ended(291);

    /* no class with a hook there holds the column: nothing to run (window.c leaves the call out
     * rather than stops -- its 'left out' path needs the hooks listed at the shared address to
     * name the overlay the call came for) */
    CHECK(khdays_native_at(0x020cc5a8) == NULL);
    {
        int module = -1;
        CHECK(khdays_overlay_function_at(0x020cc5a8, &module) == 1);
        CHECK(module == 233 || module == 291);
    }

    if (failures != 0) {
        printf("overlays_dispatch_test: %d failed\n", failures);
        return 1;
    }
    printf("overlays_dispatch_test: ok\n");
    return 0;
}
