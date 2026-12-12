/* A native sequence image drawn on the CPU (sequence_image.h), as shaders/kh2_sequence.hlsl draws it on the card:
 * for the 2D composed on the CPU (compose_records.h). */
#ifndef KHDAYS_SEQUENCE_CPU_H
#define KHDAYS_SEQUENCE_CPU_H
#include "sequence_image.h"
#include <stdint.h>
typedef struct KhdaysSequenceSource {
    const uint32_t *texels; /* RGBA8, red low */
    int width, height;
} KhdaysSequenceSource;
/* Into `out`, KSI_WIDTH x KSI_HEIGHT: `atlas`, `face` and `hd_face` the pictures its words name (no texels: none);
 * `depth` as many words, for its own use. The radar's (KSI_RADAR_MASK) are the card's alone. */
void khdays_sequence_draw_cpu(const unsigned *words, const KhdaysSequenceSource *atlas, const KhdaysSequenceSource *face,
                              const KhdaysSequenceSource *hd_face, uint32_t *out, uint32_t *depth);
#endif
