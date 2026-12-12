/* The 2D composed on the CPU's cores for a card too slow for it (gfx/compose_records.h): the threads and the memory. */
#ifndef KHDAYS_HOST_CPU_2D_H
#define KHDAYS_HOST_CPU_2D_H

#include "../../gfx/compose_records.h"

#include <stddef.h>

/* Composes engine `e`'s screen as `job` says (its picture or records, take and user are filled in here), on this
 * thread and the workers. Returns what the card is given, kept until the engine's next one, and its size in bytes;
 * NULL when it can't (the card then composes it). */
const uint32_t *khdays_cpu_2d_compose(int e, KhdaysRecordsJob *job, size_t *bytes);
/* The milliseconds the last one took. */
float khdays_cpu_2d_ms(void);
/* Ends the workers and frees the memory. */
void khdays_cpu_2d_close(void);

#endif
