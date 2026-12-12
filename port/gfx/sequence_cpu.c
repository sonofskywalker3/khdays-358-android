/* shaders/kh2_sequence.hlsl and kh2_sequence_sample.hlsli, a quad at a time over the pixels it can reach. */
#include "sequence_cpu.h"

#include <math.h>
#include <string.h>

typedef struct Colour {
    float v[4]; /* 0-255: red, green, blue, alpha */
} Colour;

static float number(const unsigned *words, unsigned at)
{
    float f;
    memcpy(&f, words + at, sizeof(f));
    return f;
}

#define FAR_TEXEL 1000000.0f /* past any picture's edge, and an int */

static float within(float x, float lo, float hi) /* (`lo` for what is no number) */
{
    return !(x > lo) ? lo : x > hi ? hi : x;
}

static int whole(float x)
{
    return (int)within(floorf(x), -FAR_TEXEL, FAR_TEXEL);
}

static Colour unpack(uint32_t t)
{
    const Colour c = {{(float)(t & 255u), (float)((t >> 8) & 255u), (float)((t >> 16) & 255u), (float)(t >> 24)}};
    return c;
}

static uint32_t pack(Colour c)
{
    uint32_t t = 0;
    for (int i = 0; i < 4; ++i) {
        t |= (uint32_t)(within(c.v[i], 0.0f, 255.0f) + 0.5f) << (8 * i);
    }
    return t;
}

static Colour texel(const KhdaysSequenceSource *s, int x, int y)
{
    x = x < 0 ? 0 : x >= s->width ? s->width - 1 : x;
    y = y < 0 ? 0 : y >= s->height ? s->height - 1 : y;
    return unpack(s->texels[(size_t)y * (size_t)s->width + (size_t)x]);
}

static Colour texture_at(const KhdaysSequenceSource *s, float u, float v, int filtered)
{
    u = within(u, 0.0f, (float)s->width);
    v = within(v, 0.0f, (float)s->height);
    if (!filtered) {
        return texel(s, (int)u, (int)v);
    }
    u -= 0.5f;
    v -= 0.5f;
    {
        const int x = (int)floorf(u), y = (int)floorf(v);
        const float fx = u - (float)x, fy = v - (float)y;
        const Colour a = texel(s, x, y), b = texel(s, x + 1, y), c = texel(s, x, y + 1), d = texel(s, x + 1, y + 1);
        Colour r;
        for (int i = 0; i < 4; ++i) {
            const float top = a.v[i] + (b.v[i] - a.v[i]) * fx, under = c.v[i] + (d.v[i] - c.v[i]) * fx;
            r.v[i] = top + (under - top) * fy;
        }
        return r;
    }
}

static Colour over(Colour dst, Colour src)
{
    const float a = src.v[3] / 255.0f, b = dst.v[3] / 255.0f * (1.0f - a), total = a + b;
    Colour r = {{0.0f, 0.0f, 0.0f, 0.0f}};
    if (total != 0.0f) {
        for (int i = 0; i < 3; ++i) {
            r.v[i] = (src.v[i] * a + dst.v[i] * b) / total;
        }
        r.v[3] = total * 255.0f;
    }
    return r;
}

static uint32_t blended(uint32_t under, Colour src, unsigned blend)
{
    const Colour dst = unpack(under);
    Colour r = over(dst, src);
    if (blend == 1u || blend == 2u) {
        const float sign = blend == 1u ? 1.0f : -1.0f;
        for (int i = 0; i < 3; ++i) {
            r.v[i] = dst.v[i] + sign * src.v[i] * src.v[3] / 255.0f;
        }
    }
    return pack(r);
}

/* The pixels [*from, *to) whose centres a span `lo` to `hi` can hold, of `size`. */
static void reach(float lo, float hi, int size, int *from, int *to)
{
    *from = (int)within(floorf(lo - 1.0f), 0.0f, (float)size);
    *to = (int)within(ceilf(hi + 1.0f), 0.0f, (float)size);
}

static void text_over(const unsigned *words, const KhdaysSequenceSource *face, const KhdaysSequenceSource *hd_face,
                      uint32_t *out)
{
    const int width = (int)words[KSI_WIDTH], height = (int)words[KSI_HEIGHT], text = words[KSI_TEXT_INSERT] != 0u;
    const float scale = text ? number(words, KSI_TEXT_SCALE) : 1.0f;
    const float x = number(words, KSI_FACE_X), y = number(words, KSI_FACE_Y);
    const float w = number(words, KSI_FACE_W), h = number(words, KSI_FACE_H);
    int x0, x1, y0, y1;
    if (words[KSI_FACE] == 0xffffffffu) {
        return;
    }
    reach(x, x + w, width, &x0, &x1);
    reach(y, y + h, height, &y0, &y1);
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            const float ax = (float)px + 0.5f, ay = (float)py + 0.5f, fx = ax - x, fy = ay - y;
            uint32_t *const to = &out[(size_t)py * (size_t)width + (size_t)px];
            Colour c, src;
            if (text) {
                const float cx = ax - number(words, KSI_TEXT_CLIP_X), cy = ay - number(words, KSI_TEXT_CLIP_Y);
                if (cx < 0.0f || cy < 0.0f || cx >= number(words, KSI_TEXT_CLIP_W) ||
                    cy >= number(words, KSI_TEXT_CLIP_H)) {
                    continue;
                }
            }
            if (fx < 0.0f || fy < 0.0f || fx >= w || fy >= h) {
                continue;
            }
            c = unpack(*to);
            if (face->texels != NULL) {
                src = texel(face, whole(fx / scale), whole(fy / scale));
                if (text) {
                    src.v[3] *= number(words, KSI_TEXT_ALPHA);
                }
                c = over(c, src);
            }
            if (words[KSI_HD_FACE] != 0xffffffffu && hd_face->texels != NULL) {
                c = over(c, texel(hd_face, whole(fx / scale), whole(fy / scale)));
            }
            *to = pack(c);
        }
    }
}

static void quad(const unsigned *words, unsigned q, const KhdaysSequenceSource *atlas, uint32_t *out, uint32_t *depth)
{
    const unsigned *const w = words + KSI_HEADER + q * KSI_QUAD_WORDS;
    const int width = (int)words[KSI_WIDTH], height = (int)words[KSI_HEIGHT];
    const float scale = number(words, KSI_SCALE), vx = number(words, KSI_VIEW_X), vy = number(words, KSI_VIEW_Y);
    const unsigned flags = w[KSI_FLAGS], z = w[KSI_DEPTH], blend = w[KSI_BLEND];
    const float p0x = number(w, 0) * scale + vx, p0y = number(w, 1) * scale + vy;
    const float ax = number(w, 5) * scale + vx - p0x, ay = number(w, 6) * scale + vy - p0y;
    const float bx = number(w, 10) * scale + vx - p0x, by = number(w, 11) * scale + vy - p0y;
    const float det = ax * by - ay * bx;
    const Colour c0 = unpack(w[4]), c1 = unpack(w[9]), c2 = unpack(w[14]), c3 = unpack(w[19]);
    float ru = 1.0f, rv = 1.0f;
    int x0, x1, y0, y1;
    if (!(fabsf(det) >= 1e-8f)) {
        return;
    }
    if ((flags & 8u) != 0u) {
        if (atlas->texels == NULL) {
            return;
        }
        ru = (float)atlas->width / (float)words[KSI_LOGICAL_W];
        rv = (float)atlas->height / (float)words[KSI_LOGICAL_H];
    }
    reach(p0x + fminf(ax, 0.0f) + fminf(bx, 0.0f), p0x + fmaxf(ax, 0.0f) + fmaxf(bx, 0.0f), width, &x0, &x1);
    reach(p0y + fminf(ay, 0.0f) + fminf(by, 0.0f), p0y + fmaxf(ay, 0.0f) + fmaxf(by, 0.0f), height, &y0, &y1);
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            const float dx = (float)px + 0.5f - p0x, dy = (float)py + 0.5f - p0y;
            const float sn = dx * by - dy * bx, tn = ax * dy - ay * dx;
            const size_t at = (size_t)py * (size_t)width + (size_t)px;
            float s, t;
            Colour src = {{255.0f, 255.0f, 255.0f, 255.0f}};
            if (det > 0.0f ? (sn < 0.0f || sn >= det || tn < 0.0f || tn >= det)
                           : (sn > 0.0f || sn <= det || tn > 0.0f || tn <= det)) {
                continue;
            }
            if ((flags & 1u) != 0u && z < depth[at]) {
                continue;
            }
            if ((flags & 2u) != 0u) {
                depth[at] = z;
            }
            if ((flags & 4u) == 0u) {
                continue;
            }
            s = sn / det;
            t = tn / det;
            if ((flags & 8u) != 0u) {
                const float u = number(w, 2) + (number(w, 7) - number(w, 2)) * s + (number(w, 12) - number(w, 2)) * t;
                const float v = number(w, 3) + (number(w, 8) - number(w, 3)) * s + (number(w, 13) - number(w, 3)) * t;
                src = texture_at(atlas, u * ru, v * rv, (flags & 16u) != 0u);
            }
            for (int i = 0; i < 4; ++i) {
                const float tint = s + t <= 1.0f ? c0.v[i] + (c1.v[i] - c0.v[i]) * s + (c2.v[i] - c0.v[i]) * t
                                                 : c3.v[i] + (c2.v[i] - c3.v[i]) * (1.0f - s) +
                                                       (c1.v[i] - c3.v[i]) * (1.0f - t);
                src.v[i] = within(src.v[i] * tint / 128.0f, 0.0f, 255.0f);
            }
            out[at] = blended(out[at], src, blend);
        }
    }
}

void khdays_sequence_draw_cpu(const unsigned *words, const KhdaysSequenceSource *atlas, const KhdaysSequenceSource *face,
                              const KhdaysSequenceSource *hd_face, uint32_t *out, uint32_t *depth)
{
    const size_t pixels = (size_t)words[KSI_WIDTH] * (size_t)words[KSI_HEIGHT];
    const unsigned count = words[KSI_COUNT] < KSI_MAX_QUADS ? words[KSI_COUNT] : KSI_MAX_QUADS;
    const unsigned insert = words[KSI_TEXT_INSERT];
    memset(out, 0, pixels * sizeof(*out));
    memset(depth, 0, pixels * sizeof(*depth));
    for (unsigned q = 0; q <= count; ++q) {
        if (insert == q + 1u) {
            text_over(words, face, hd_face, out);
        }
        if (q < count) {
            quad(words, q, atlas, out, depth);
        }
    }
    if (insert == 0u) {
        text_over(words, face, hd_face, out);
    }
}
