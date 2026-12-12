/* A screen's 2D composed on the CPU (compose_records.c), the 3D put in by the card (shaders/records2d.hlsl): for
 * cards whose compute is too slow for compose2d.hlsl. A DS pixel's record holds what kd_pixel and kd_pixel_wide
 * (compose.h) need once everything but the 3D is known; kd_record_colour finishes it with the 3D at an output pixel,
 * exactly as they would. Shared C/HLSL; the includer has compose_core.h's needs. */
#ifndef KHDAYS_GFX_RECORDS2D_H
#define KHDAYS_GFX_RECORDS2D_H

#include "compose_core.h"

/* A record: four words. Word 0: */
#define KR_KIND_SHIFT 30u
#define KR_FINAL 0u   /* word 1 is the colour, RGBA8 as the screen's texture holds it */
#define KR_MIXED 1u   /* the 3D decides it: the fields below */
#define KR_PLACES 2u  /* not the same at every place in the DS pixel: word 1 is the first of N x N records, by rows */
#define KR_LAYERS 0u  /* the three topmost things without the 3D, 3 bits each (a layer, KD_LAYER_SPRITE, _BACKDROP) */
#define KR_RANK 9u    /* 2 bits: how many of them are over the 3D; 3: it does not show */
#define KR_THROUGH 11u /* 2 bits: which of the first two lets what is under it show; 3: none */
#define KR_SEEN 13u   /* 7 bits: KD_SEE_THROUGH of that one */
#define KR_EFFECTS 20u /* the window lets the colour effects apply */
#define KR_SPRITE_MODE 21u /* 2 bits */
#define KR_OVER 23u   /* 7 bits: KD_SEE_THROUGH of the first one, a sprite's, which is then the one unless the 3D lies
                       * over it; 0: none (compose.h kd_through) */
/* words 1-3: their colours, as kd_keep leaves them */

typedef struct KdRecord {
    uint word[4];
} KdRecord;

/* The two topmost things of a record with the 3D (colour c3) where it shows, item `skip` left out (3: none). */
KD_FN KdPick kd_record_pick(KdRecord r, uint shows3d, uint c3, uint skip)
{
    const uint rank = (r.word[0] >> KR_RANK) & 3u;
    KdPick t;
    uint found = 0u, i;
    t.layer0 = KD_LAYER_BACKDROP;
    t.c0 = r.word[3];
    t.layer1 = KD_LAYER_BACKDROP;
    t.c1 = r.word[3];
    for (i = 0u; i < 3u && found < 2u; ++i) {
        if (shows3d != 0u && rank == i) {
            if (found == 0u) {
                t.layer0 = 0u;
                t.c0 = c3;
            } else {
                t.layer1 = 0u;
                t.c1 = c3;
            }
            ++found;
        }
        if (found < 2u && i != skip) {
            const uint layer = (r.word[0] >> (KR_LAYERS + 3u * i)) & 7u;
            const uint c = i == 0u ? r.word[1] : i == 1u ? r.word[2] : r.word[3];
            if (found == 0u) {
                t.layer0 = layer;
                t.c0 = c;
            } else {
                t.layer1 = layer;
                t.c1 = c;
            }
            ++found;
        }
    }
    return t;
}

/* compose.h kd_split on a record. */
KD_FN uint kd_record_split(uint flags, uint blendw, uint coef, uint backdrop, KdRecord r, uint a3, uint skip)
{
    const uint eff = ((r.word[0] >> KR_EFFECTS) & 1u) != 0u ? 0x20u : 0u;
    const uint mode = (r.word[0] >> KR_SPRITE_MODE) & 3u;
    const uint is3d =
        (flags & KDF_BG0_IS_3D) != 0u && (flags & (1u << KDF_BG_ON_SHIFT)) != 0u ? 1u : 0u;
    const uint shows3d = is3d != 0u && a3 != 0u ? 1u : 0u;
    const KdPick t = kd_record_pick(r, shows3d, 0u, skip);
    uint k, w, f, sh;
    if (is3d != 0u && t.layer0 == 0u && t.layer1 == KD_LAYER_BACKDROP && a3 < 31u &&
        ((blendw >> 8) & (1u << KD_LAYER_BACKDROP)) != 0u) {
        const uint eva = a3 / 2u, bd = kd_fine(backdrop & 0x7fffu);
        uint kb = 0u;
        for (sh = 0u; sh < 24u; sh += 8u) {
            kb |= (((bd >> sh) & 255u) * (16u - eva) / 16u) << sh;
        }
        return kb | ((1u + (eva * 254u + 8u) / 16u) << 24);
    }
    if (t.layer0 == KD_LAYER_BACKDROP ||
        (is3d != 0u && t.layer0 == 0u && (a3 >= 31u || t.layer1 == KD_LAYER_BACKDROP))) {
        return 0u;
    }
    if (is3d != 0u && t.layer1 == 0u && eff != 0u && ((blendw >> 8) & 1u) != 0u) {
        const uint semi = t.layer0 == KD_LAYER_SPRITE && (mode == 1u || mode == 3u) ? 1u : 0u;
        const uint alpha = (blendw & (1u << t.layer0)) != 0u && ((blendw >> 16) & 3u) == 1u ? 1u : 0u;
        if ((semi != 0u || alpha != 0u) && (coef & 31u) == 0u && ((coef >> 8) & 31u) >= 16u) {
            return 0u;
        }
    }
    k = kd_effects(flags, blendw, coef, eff, t.layer0, t.c0, t.layer1, t.c1, mode, a3, 0u);
    w = k;
    if (shows3d != 0u) {
        const KdPick white = kd_record_pick(r, 1u, 0x7fffu, skip);
        w = kd_effects(flags, blendw, coef, eff, white.layer0, white.c0, white.layer1, white.c1, mode, a3, 0xffffffu);
    }
    if ((flags & KDF_FINE) == 0u) {
        k = kd_fine(k & 0x7fffu);
        w = kd_fine(w & 0x7fffu);
    }
    f = ((w >> 8) & 255u) > ((k >> 8) & 255u) ? ((w >> 8) & 255u) - ((k >> 8) & 255u) : 0u;
    return (k & 0xffffffu) | ((1u + (f * 254u + 127u) / 255u) << 24);
}

/* A KR_MIXED record's colour where the 3D is p3 (KD_3D's value; `in3d` 0 beside the 3D's columns), as kd_pixel and
 * kd_pixel_wide give it. The description's KD_FLAGS, KD_BLEND, KD_COEF, KD_MASTER and KD_BACKDROP. */
KD_FN uint kd_record_colour(uint flags, uint blendw, uint coef, uint master, uint backdrop, KdRecord r, uint p3,
                            uint in3d)
{
    const uint over = ((r.word[0] >> KR_RANK) & 3u) != 0u || in3d == 0u || ((p3 >> 24) & 31u) == 0u
                          ? (r.word[0] >> KR_OVER) & 0x7fu
                          : 0u;
    const uint through = over != 0u ? 0u : (r.word[0] >> KR_THROUGH) & 3u;
    const float t = 1.0f - (float)(over != 0u ? over : (r.word[0] >> KR_SEEN) & 0x7fu) / 127.0f;
    uint result;
    if ((flags & KDF_SPLIT) != 0u) {
        /* beside its columns the 3D counts as drawn; moved over the 2D (bit 29), as not there */
        const uint a3 = in3d == 0u ? 31u : ((p3 >> 29) & 1u) != 0u ? 0u : (p3 >> 24) & 31u;
        result = kd_record_split(flags, blendw, coef, backdrop, r, a3, 3u);
        if (through < 2u) {
            result = kd_mix_split(result, kd_record_split(flags, blendw, coef, backdrop, r, a3, through), t);
        }
        return result;
    }
    {
        const uint eff = ((r.word[0] >> KR_EFFECTS) & 1u) != 0u ? 0x20u : 0u;
        const uint mode = (r.word[0] >> KR_SPRITE_MODE) & 3u;
        const uint alpha3d = in3d != 0u ? (p3 >> 24) & 31u : 0u;
        const uint shows3d =
            (flags & KDF_BG0_IS_3D) != 0u && (flags & (1u << KDF_BG_ON_SHIFT)) != 0u && alpha3d != 0u ? 1u : 0u;
        const uint c3 = ((p3 >> 1) & 31u) | (((p3 >> 9) & 31u) << 5) | (((p3 >> 17) & 31u) << 10);
        KdPick a = kd_record_pick(r, shows3d, c3, 3u);
        result = kd_effects(flags, blendw, coef, eff, a.layer0, a.c0, a.layer1, a.c1, mode, alpha3d, p3 & 0xffffffu);
        if (through < 2u) {
            uint below;
            a = kd_record_pick(r, shows3d, c3, through);
            below =
                kd_effects(flags, blendw, coef, eff, a.layer0, a.c0, a.layer1, a.c1, mode, alpha3d, p3 & 0xffffffu);
            result = (flags & KDF_FINE) != 0u ? kd_mix8(result, below, t) : kd_mix5(result, below, t);
        }
    }
    return (flags & KDF_FINE) != 0u ? kd_bright8(result, master) : kd_bright(result, master);
}

#endif
