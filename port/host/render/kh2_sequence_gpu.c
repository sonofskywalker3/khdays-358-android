/* The native sequence image compute pass; existing UI images and the existing atlas store. */
#include "kh2_sequence_gpu.h"
#include "gpu_hd.h"
#include "../../gfx/sequence_cpu.h"
#include "../../runtime/mods/textures.h"
#include "generated/kh2_sequence_cs.h"

static SDL_GPUDevice *device;
static SDL_GPUComputePipeline *pipeline;
static SDL_GPUBuffer *commands;
static SDL_GPUTransferBuffer *upload;

/* The pictures drawn here and what they were last drawn from (khdays_sequence_gpu_texels). */
#define DRAWN_MOST 64
static struct {
    KhdaysSequenceImage *program; /* NULL: unused */
    unsigned id;
    uint32_t version;    /* the replacement's when it was drawn over */
    uint32_t sources[3]; /* the versions of the pictures `texels` was drawn from */
    uint32_t *texels;    /* and as many words of depth after them */
    size_t pixels;       /* they have room for */
    uint32_t serial;
    int stale;
    Uint64 used;
} drawn[DRAWN_MOST];
static Uint64 drawn_times;
static uint32_t drawn_serial;
#define FORGOTTEN_MOST 65536u
static uint32_t forgotten[FORGOTTEN_MOST / 32u]; /* a bit a picture drawn here and no longer kept above */

static int drawn_at(unsigned id)
{
    for (int i = 0; i < DRAWN_MOST; ++i) {
        if (drawn[i].program != NULL && drawn[i].id == id)
            return i;
    }
    return -1;
}

static void note_drawn(const KhdaysSequenceImage *image)
{
    const unsigned id = image->words[KSI_OUTPUT];
    const size_t bytes = (KSI_HEADER + (size_t)image->words[KSI_COUNT] * KSI_QUAD_WORDS) * 4u;
    int i = drawn_at(id);
    if (i < 0) {
        i = 0;
        for (int k = 0; k < DRAWN_MOST && drawn[i].program != NULL; ++k) {
            if (drawn[k].program == NULL || drawn[k].used < drawn[i].used)
                i = k;
        }
        if (drawn[i].program == NULL)
            drawn[i].program = SDL_malloc(sizeof(KhdaysSequenceImage));
        if (drawn[i].program == NULL)
            return;
        if (drawn[i].used != 0 && drawn[i].id < FORGOTTEN_MOST)
            forgotten[drawn[i].id / 32u] |= 1u << (drawn[i].id % 32u);
        drawn[i].id = id;
        drawn[i].stale = 1;
        SDL_memcpy(drawn[i].program, image, bytes);
    } else if (SDL_memcmp(drawn[i].program, image, bytes) != 0) {
        SDL_memcpy(drawn[i].program, image, bytes);
        drawn[i].stale = 1;
    }
    drawn[i].version = khdays_textures_version((int)id);
    drawn[i].used = ++drawn_times;
}

int khdays_sequence_gpu_drew(unsigned id)
{
    const int i = drawn_at(id);
    if (i < 0)
        return id >= FORGOTTEN_MOST || (forgotten[id / 32u] >> (id % 32u) & 1u) != 0u;
    return drawn[i].version == khdays_textures_version((int)id);
}

const uint32_t *khdays_sequence_gpu_texels(unsigned id, uint32_t *serial)
{
    static const unsigned from[3] = {KSI_ATLAS, KSI_FACE, KSI_HD_FACE};
    const int i = drawn_at(id);
    const KhdaysTextureReplacement *to = khdays_textures_replacement((int)id);
    KhdaysSequenceSource sources[3];
    const unsigned *words;
    size_t pixels;
    if (i < 0 || to == NULL)
        return NULL;
    words = drawn[i].program->words;
    pixels = (size_t)words[KSI_WIDTH] * words[KSI_HEIGHT];
    if (words[KSI_RADAR_MASK] != 0u || pixels == 0 || words[KSI_WIDTH] != (unsigned)to->width ||
        words[KSI_HEIGHT] != (unsigned)to->height)
        return NULL;
    for (int k = 0; k < 3; ++k) {
        const unsigned source = words[from[k]];
        uint32_t version = 0;
        SDL_zero(sources[k]);
        if (source != 0xffffffffu && source < (unsigned)khdays_textures_replacements()) {
            const KhdaysTextureReplacement *r = khdays_textures_replacement((int)source);
            if (khdays_sequence_gpu_drew(source))
                return NULL; /* drawn from another drawn here */
            version = khdays_textures_version((int)source);
            sources[k].texels = r->rgba;
            sources[k].width = r->width;
            sources[k].height = r->height;
        }
        if (drawn[i].sources[k] != version) {
            drawn[i].sources[k] = version;
            drawn[i].stale = 1;
        }
    }
    if (pixels > drawn[i].pixels) {
        SDL_free(drawn[i].texels);
        drawn[i].texels = SDL_malloc(pixels * 2u * sizeof(uint32_t));
        drawn[i].pixels = drawn[i].texels != NULL ? pixels : 0;
        drawn[i].stale = 1;
    }
    if (drawn[i].texels == NULL)
        return NULL;
    if (drawn[i].stale) {
        for (int k = 0; k < 3; ++k) {
            /* (each held once: the same lock is not taken twice) */
            if (sources[k].texels != NULL && (k < 1 || words[from[k]] != words[from[0]]) &&
                (k < 2 || words[from[k]] != words[from[1]]))
                khdays_textures_read_begin((int)words[from[k]]);
        }
        khdays_sequence_draw_cpu(words, &sources[0], &sources[1], &sources[2], drawn[i].texels,
                                 drawn[i].texels + drawn[i].pixels);
        for (int k = 0; k < 3; ++k) {
            if (sources[k].texels != NULL && (k < 1 || words[from[k]] != words[from[0]]) &&
                (k < 2 || words[from[k]] != words[from[1]]))
                khdays_textures_read_end((int)words[from[k]]);
        }
        drawn[i].serial = ++drawn_serial;
        drawn[i].stale = 0;
    }
    *serial = drawn[i].serial;
    return drawn[i].texels;
}

void khdays_sequence_gpu_close(void)
{
    for (int i = 0; i < DRAWN_MOST; ++i) {
        SDL_free(drawn[i].program);
        SDL_free(drawn[i].texels);
        SDL_zero(drawn[i]);
    }
    SDL_zeroa(forgotten);
    if (device) {
        if (pipeline)
            SDL_ReleaseGPUComputePipeline(device, pipeline);
        if (commands)
            SDL_ReleaseGPUBuffer(device, commands);
        if (upload)
            SDL_ReleaseGPUTransferBuffer(device, upload);
    }
    device = NULL;
    pipeline = NULL;
    commands = NULL;
    upload = NULL;
}

int khdays_sequence_gpu_open(SDL_GPUDevice *d)
{
    if (device == d && pipeline && commands && upload)
        return 1;
    khdays_sequence_gpu_close();
    device = d;
    SDL_GPUComputePipelineCreateInfo info;
    SDL_zero(info);
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
    if (formats & SDL_GPU_SHADERFORMAT_DXIL) {
        info.code = kh2_sequence_cs_dxil;
        info.code_size = kh2_sequence_cs_dxil_size;
        info.format = SDL_GPU_SHADERFORMAT_DXIL;
    } else if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
        info.code = kh2_sequence_cs_spirv;
        info.code_size = kh2_sequence_cs_spirv_size;
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    } else if (formats & SDL_GPU_SHADERFORMAT_MSL) {
        info.code = kh2_sequence_cs_msl;
        info.code_size = kh2_sequence_cs_msl_size - 1;
        info.format = SDL_GPU_SHADERFORMAT_MSL;
    } else
        return SDL_SetError("no supported shader format for native sequences");
    info.entrypoint = KH2_SEQUENCE_CS_ENTRY;
    info.num_readonly_storage_buffers = 1;
    info.num_readwrite_storage_buffers = 1;
    info.threadcount_x = info.threadcount_y = 8;
    info.threadcount_z = 1;
    pipeline = SDL_CreateGPUComputePipeline(device, &info);
    SDL_GPUBufferCreateInfo buffer_info;
    SDL_zero(buffer_info);
    buffer_info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
    buffer_info.size = sizeof(KhdaysSequenceImage);
    commands = SDL_CreateGPUBuffer(device, &buffer_info);
    SDL_GPUTransferBufferCreateInfo transfer_info;
    SDL_zero(transfer_info);
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_info.size = sizeof(KhdaysSequenceImage);
    upload = SDL_CreateGPUTransferBuffer(device, &transfer_info);
    return pipeline && commands && upload;
}

int khdays_sequence_gpu_draw(SDL_GPUDevice *d, SDL_GPUCommandBuffer *cmd, const KhdaysSequenceImage *image)
{
    if (image->words[KSI_COUNT] == 0 && !image->words[KSI_CLEAR])
        return 1;
    /* its picture not on the card (no room for it yet): drawn there it would cover the pictures after the
     * place its entry gives */
    if (!khdays_gpu_hd_on_card(image->words[KSI_OUTPUT]))
        return 1;
    if (image->words[KSI_COUNT] > KSI_MAX_QUADS || !khdays_sequence_gpu_open(d))
        return 0;
    note_drawn(image);
    const Uint32 bytes = (KSI_HEADER + image->words[KSI_COUNT] * KSI_QUAD_WORDS) * 4u;
    void *mapped = SDL_MapGPUTransferBuffer(device, upload, true);
    if (!mapped)
        return 0;
    SDL_memcpy(mapped, image, bytes);
    SDL_UnmapGPUTransferBuffer(device, upload);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation from = {upload, 0};
    const SDL_GPUBufferRegion to = {commands, 0, bytes};
    SDL_UploadToGPUBuffer(copy, &from, &to, true);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUStorageBufferReadWriteBinding target;
    SDL_zero(target);
    target.buffer = khdays_gpu_hd_buffer();
    khdays_gpu_hd_written();
    SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(cmd, NULL, 0, &target, 1);
    SDL_BindGPUComputePipeline(pass, pipeline);
    SDL_BindGPUComputeStorageBuffers(pass, 0, &commands, 1);
    SDL_DispatchGPUCompute(pass, (image->words[KSI_WIDTH] + 7u) / 8u, (image->words[KSI_HEIGHT] + 7u) / 8u, 1);
    SDL_EndGPUComputePass(pass);
    return 1;
}
