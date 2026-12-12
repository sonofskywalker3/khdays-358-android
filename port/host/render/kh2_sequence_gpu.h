#ifndef KHDAYS_SEQUENCE_GPU_H
#define KHDAYS_SEQUENCE_GPU_H
#include <SDL3/SDL.h>
#include "../../gfx/sequence_image.h"
/* Whether the card has drawn replacement `id` itself since the runtime last wrote it: the runtime's copy of its texels
 * is then not what shows. */
int khdays_sequence_gpu_drew(unsigned id);
/* That picture as the card drew it last, drawn on the CPU when its commands or their pictures changed (gfx/
 * sequence_cpu.h), by khdays_gfx_render's thread alone; `serial` another number then. NULL: the card's alone. */
const uint32_t *khdays_sequence_gpu_texels(unsigned id, uint32_t *serial);
int khdays_sequence_gpu_draw(SDL_GPUDevice *device, SDL_GPUCommandBuffer *cmd, const KhdaysSequenceImage *image);
int khdays_sequence_gpu_open(SDL_GPUDevice *device);
void khdays_sequence_gpu_close(void);
#endif
