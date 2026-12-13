/* A texel of a picture where nothing but the 3D shows, over a plain colour: most of a field. What kd_record_colour
 * (records2d.h) and ko_pixel (onescreen.h) come to there, for shaders/only3d.hlsl, which a weak card runs far faster
 * than theirs. Shared C/HLSL; the includer has compose_core.h's needs. */
#ifndef KHDAYS_GFX_ONLY3D_H
#define KHDAYS_GFX_ONLY3D_H

#include "compose_core.h"

/* What the texel is for: */
#define KT_SCREEN 0u  /* a screen of its own: the 3D over the backdrop (kd_record_colour) */
#define KT_SPLIT 1u   /* the one-screen picture's 2D apart from its 3D (kd_record_split): what it lays over the 3D */
#define KT_PICTURE 2u /* the one-screen picture where no shape is (ko_pixel) */

/* The colour, RGBA8, where the 3D is p3 (KD_3D's value). `fine`: 8 bits a channel, not the DS's 6; `blends`: the
 * translucent 3D is laid over what is under it; `under`: the backdrop, BGR555 (for KT_PICTURE, 8 bits a channel). */
KD_FN uint kt_colour(uint form, uint fine, uint blends, uint under, uint master, uint p3)
{
    const uint alpha = (p3 >> 24) & 31u;
    if (form == KT_SPLIT) {
        const uint eva = alpha / 2u, bd = kd_fine(under & 0x7fffu);
        uint kb = 0u, sh;
        if (blends == 0u || alpha == 0u || alpha == 31u || ((p3 >> 29) & 1u) != 0u) {
            return 0u;
        }
        for (sh = 0u; sh < 24u; sh += 8u) {
            kb |= (((bd >> sh) & 255u) * (16u - eva) / 16u) << sh;
        }
        return kb | ((1u + (eva * 254u + 8u) / 16u) << 24);
    }
    if (form == KT_PICTURE) {
        uint c = under;
        if (alpha != 0u) {
            c = fine != 0u ? p3 & 0xffffffu : (p3 & 0x3f3f3fu) << 2 | ((p3 >> 4) & 0x030303u);
        }
        return kd_bright8(c, master) | 0xff000000u;
    }
    if (fine != 0u) {
        uint c = kd_fine(under);
        if (alpha != 0u) {
            c = blends != 0u && alpha < 31u ? kd_blend8(p3 & 0xffffffu, c, alpha / 2u, 16u - alpha / 2u) : p3 & 0xffffffu;
        }
        return kd_bright8(c, master) | 0xff000000u;
    }
    {
        uint c = under;
        if (alpha != 0u) {
            const uint c3 = ((p3 >> 1) & 31u) | (((p3 >> 9) & 31u) << 5) | (((p3 >> 17) & 31u) << 10);
            c = blends != 0u && alpha < 31u ? kd_blend(c3, under, alpha / 2u, 16u - alpha / 2u) : c3;
        }
        c = kd_bright(c, master);
        return 0xff000000u | (c & 0x3f3f3fu) << 2 | ((c >> 4) & 0x030303u);
    }
}

/* As kt_colour for KT_SCREEN and KT_SPLIT, the 3D over the colour `c` of `layer` (KD_LAYER_*, as kd_keep leaves it)
 * with nothing blended but the translucent 3D, and that only where the description's `blendw` has the layer under it. */
KD_FN uint kt_over(uint form, uint fine, uint blendw, uint layer, uint c, uint master, uint p3)
{
    const uint blends = (blendw >> (8u + layer)) & 1u;
    const uint alpha = form == KT_SPLIT && ((p3 >> 29) & 1u) != 0u ? 0u : (p3 >> 24) & 31u;
    const uint eva = alpha / 2u, evb = 16u - alpha / 2u;
    uint c8;
    if (layer == KD_LAYER_BACKDROP) {
        return kt_colour(form, fine, blends, c, master, p3);
    }
    if (fine == 0u && (c & KD_HD) != 0u) {
        c = ((c >> 3) & 31u) | (((c >> 11) & 31u) << 5) | (((c >> 19) & 31u) << 10); /* as kd_effects cuts it down */
    }
    c8 = (c & KD_HD) != 0u ? c & 0xffffffu : kd_fine(c);
    if (form == KT_SPLIT) {
        uint k = 0u, w = 0xffffffu; /* with the 3D black, and white */
        if (alpha == 0u) {
            return c8 | 1u << 24;
        }
        if (alpha == 31u) {
            return 0u;
        }
        if (blends != 0u && fine != 0u) {
            k = kd_blend8(0u, c8, eva, evb);
            w = kd_blend8(0xffffffu, c8, eva, evb);
        } else if (blends != 0u) {
            k = kd_fine(kd_blend(0u, c, eva, evb));
            w = kd_fine(kd_blend(0x7fffu, c, eva, evb));
        }
        w = (w >> 8) & 255u;
        w = w > ((k >> 8) & 255u) ? w - ((k >> 8) & 255u) : 0u;
        return k | (1u + (w * 254u + 127u) / 255u) << 24;
    }
    if (fine != 0u) {
        if (alpha != 0u) {
            c8 = blends != 0u && alpha < 31u ? kd_blend8(p3 & 0xffffffu, c8, eva, evb) : p3 & 0xffffffu;
        }
        return kd_bright8(c8, master) | 0xff000000u;
    }
    if (alpha != 0u) {
        const uint c3 = ((p3 >> 1) & 31u) | (((p3 >> 9) & 31u) << 5) | (((p3 >> 17) & 31u) << 10);
        c = blends != 0u && alpha < 31u ? kd_blend(c3, c, eva, evb) : c3;
    }
    c = kd_bright(c, master);
    return 0xff000000u | (c & 0x3f3f3fu) << 2 | ((c >> 4) & 0x030303u);
}

#endif
