/* Pure pixel work for the Artwork Pipeline; see art_image.h. */
#include "platform/art_image.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"

bs_image bs_image_new(int w, int h, int channels)
{
    bs_image img = {.w = w, .h = h, .channels = channels};
    img.px = bs_xcalloc((size_t)w * (size_t)h * (size_t)channels + 1, 1);
    return img;
}

void bs_image_free(bs_image *img)
{
    free(img->px);
    *img = (bs_image){0};
}

void bs_image_fit_size(int w, int h, int max_w, int max_h, int *out_w, int *out_h)
{
    double s = 1.0;
    if (w > max_w)
        s = (double)max_w / w;
    if (h * s > max_h)
        s = (double)max_h / h;
    int ow = (int)lround(w * s), oh = (int)lround(h * s);
    *out_w = ow < 1 ? 1 : ow > max_w ? max_w : ow;
    *out_h = oh < 1 ? 1 : oh > max_h ? max_h : oh;
}

/* ---- Resampling --------------------------------------------------------------- */

/* For each output position along one axis: the first source index and the
 * normalised weights of the source pixels it covers. */
typedef struct taps {
    int *first;
    int *count;
    float *weights; /* count[i] weights per output, at offset[i] */
    int *offset;
} taps;

static taps make_taps(int src, int dst)
{
    double scale = (double)src / dst;
    double support = scale > 1 ? scale : 1;
    taps t = {
        .first = bs_xmalloc(sizeof(int) * (size_t)dst),
        .count = bs_xmalloc(sizeof(int) * (size_t)dst),
        .offset = bs_xmalloc(sizeof(int) * (size_t)dst),
    };
    int max_taps = (int)ceil(support * 2) + 2;
    t.weights = bs_xmalloc(sizeof(float) * (size_t)dst * (size_t)max_taps);
    for (int i = 0; i < dst; i++) {
        double centre = (i + 0.5) * scale - 0.5;
        int lo = (int)floor(centre - support) + 1, hi = (int)ceil(centre + support) - 1;
        /* Taps outside the image are dropped (and the rest renormalised)
         * rather than clamped, so edges aren't biased toward the edge pixel. */
        lo = lo < 0 ? 0 : lo;
        hi = hi > src - 1 ? src - 1 : hi;
        if (hi < lo)
            hi = lo = centre < 0 ? 0 : src - 1;
        if (hi - lo + 1 > max_taps)
            hi = lo + max_taps - 1;
        t.first[i] = lo;
        t.offset[i] = i * max_taps;
        double sum = 0;
        int n = 0;
        for (int j = lo; j <= hi; j++, n++) {
            double w = 1 - fabs(j - centre) / support;
            w = w > 0 ? w : 0;
            t.weights[t.offset[i] + n] = (float)w;
            sum += w;
        }
        t.count[i] = n;
        for (int k = 0; k < n; k++)
            t.weights[t.offset[i] + k] = sum > 0 ? (float)(t.weights[t.offset[i] + k] / sum) : 1.0f / n;
    }
    return t;
}

static void free_taps(taps *t)
{
    free(t->first);
    free(t->count);
    free(t->offset);
    free(t->weights);
}

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline uint8_t to_byte(float v) { return (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5f); }

/* Both passes over float pixels of c channels, into `out` (w * h * c
 * floats). With `premultiply` (4 channels), colour is multiplied by alpha
 * (0..1) as it is read, so it is summed weighted by alpha. */
static void resample(const bs_image *src, int w, int h, const taps *tx, const taps *ty, bool premultiply, float *out)
{
    int c = src->channels;
    float *mid = bs_xmalloc(sizeof(float) * (size_t)w * (size_t)src->h * (size_t)c);
    for (int y = 0; y < src->h; y++) {
        const uint8_t *row = src->px + (size_t)y * src->w * c;
        float *mrow = mid + (size_t)y * w * c;
        for (int x = 0; x < w; x++) {
            float acc[4] = {0};
            for (int k = 0; k < tx->count[x]; k++) {
                float wt = tx->weights[tx->offset[x] + k];
                const uint8_t *p = row + (size_t)clampi(tx->first[x] + k, 0, src->w - 1) * c;
                float a = premultiply ? p[3] / 255.0f : 1.0f;
                for (int ch = 0; ch < c; ch++)
                    acc[ch] += wt * p[ch] * (ch < 3 ? a : 1.0f);
            }
            memcpy(mrow + (size_t)x * c, acc, sizeof(float) * (size_t)c);
        }
    }
    for (int y = 0; y < h; y++) {
        float *orow = out + (size_t)y * w * c;
        for (int x = 0; x < w; x++) {
            float acc[4] = {0};
            for (int k = 0; k < ty->count[y]; k++) {
                float wt = ty->weights[ty->offset[y] + k];
                const float *p = mid + ((size_t)clampi(ty->first[y] + k, 0, src->h - 1) * w + x) * c;
                for (int ch = 0; ch < c; ch++)
                    acc[ch] += wt * p[ch];
            }
            memcpy(orow + (size_t)x * c, acc, sizeof(float) * (size_t)c);
        }
    }
    free(mid);
}

static bool opaque(const bs_image *img)
{
    size_t n = (size_t)img->w * img->h;
    for (size_t i = 0; i < n; i++)
        if (img->px[i * 4 + 3] != 255)
            return false;
    return true;
}

bs_image bs_image_resize(const bs_image *src, int w, int h)
{
    int c = src->channels;
    bs_image out = bs_image_new(w, h, c);
    if (!src->px || src->w <= 0 || src->h <= 0)
        return out;
    taps tx = make_taps(src->w, w), ty = make_taps(src->h, h);
    size_t n = (size_t)w * h;
    float *plain = bs_xmalloc(sizeof(float) * n * (size_t)c);
    resample(src, w, h, &tx, &ty, false, plain);
    /* PL-15: with alpha, colour is weighted by it (premultiplied, then
     * divided back out), so the colour under transparent pixels (black,
     * in most PNGs) doesn't darken the edges. Where everything summed is
     * transparent, the plain average stands (a JPEG made from the image
     * drops alpha and shows it). */
    float *weighted = NULL;
    if (c == 4 && !opaque(src)) {
        weighted = bs_xmalloc(sizeof(float) * n * 4);
        resample(src, w, h, &tx, &ty, true, weighted);
    }
    for (size_t i = 0; i < n; i++) {
        const float *p = plain + i * c;
        uint8_t *o = out.px + i * c;
        for (int ch = 0; ch < c; ch++)
            o[ch] = to_byte(p[ch]);
        if (weighted) {
            float a = weighted[i * 4 + 3] / 255.0f; /* the same alpha as plain's */
            if (a > 1e-4f)
                for (int ch = 0; ch < 3; ch++)
                    o[ch] = to_byte(weighted[i * 4 + ch] / a);
        }
    }
    free(plain);
    free(weighted);
    free_taps(&tx);
    free_taps(&ty);
    return out;
}

bs_image bs_image_cover(const bs_image *src, int w, int h)
{
    /* The largest centred w:h window of the source. */
    int cw = src->w, ch = (int)lround((double)src->w * h / w);
    if (ch > src->h) {
        ch = src->h;
        cw = (int)lround((double)src->h * w / h);
    }
    cw = clampi(cw, 1, src->w);
    ch = clampi(ch, 1, src->h);
    int x0 = (src->w - cw) / 2, y0 = (src->h - ch) / 2;
    bs_image crop = bs_image_new(cw, ch, src->channels);
    for (int y = 0; y < ch; y++)
        memcpy(crop.px + (size_t)y * cw * src->channels,
               src->px + ((size_t)(y0 + y) * src->w + x0) * src->channels, (size_t)cw * src->channels);
    bs_image out = bs_image_resize(&crop, w, h);
    bs_image_free(&crop);
    return out;
}

/* ---- Blur, darken, backdrop ------------------------------------------------- */

/* One box pass along a line of `n` pixels `stride` bytes apart. */
static void box_line(uint8_t *line, int n, size_t stride, int c, int r, uint8_t *tmp)
{
    for (int i = 0; i < n; i++)
        memcpy(tmp + (size_t)i * c, line + (size_t)i * stride, (size_t)c);
    for (int ch = 0; ch < c; ch++) {
        int sum = 0;
        for (int k = -r; k <= r; k++)
            sum += tmp[(size_t)clampi(k, 0, n - 1) * c + ch];
        for (int i = 0; i < n; i++) {
            line[(size_t)i * stride + ch] = (uint8_t)((sum + r) / (2 * r + 1));
            sum += tmp[(size_t)clampi(i + r + 1, 0, n - 1) * c + ch] - tmp[(size_t)clampi(i - r, 0, n - 1) * c + ch];
        }
    }
}

void bs_image_blur(bs_image *img, int radius)
{
    if (radius <= 0 || !img->px)
        return;
    int c = img->channels;
    uint8_t *tmp = bs_xmalloc((size_t)(img->w > img->h ? img->w : img->h) * c);
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < img->h; y++)
            box_line(img->px + (size_t)y * img->w * c, img->w, (size_t)c, c, radius, tmp);
        for (int x = 0; x < img->w; x++)
            box_line(img->px + (size_t)x * c, img->h, (size_t)img->w * c, c, radius, tmp);
    }
    free(tmp);
}

static float smoothstep(float e0, float e1, float x)
{
    float t = (x - e0) / (e1 - e0);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

float bs_backdrop_shade(float base, float fx, float fy)
{
    float left = 1 - 0.5f * (1 - smoothstep(0, 0.6f, fx));
    float bottom = 1 - 0.65f * smoothstep(0.4f, 1, fy);
    return base * left * bottom;
}

void bs_image_bake_backdrop(bs_image *img, float base)
{
    int c = img->channels;
    float *col = bs_xmalloc(sizeof(float) * (size_t)img->w);
    for (int x = 0; x < img->w; x++)
        col[x] = img->w > 1 ? (float)x / (img->w - 1) : 1;
    for (int y = 0; y < img->h; y++) {
        float fy = img->h > 1 ? (float)y / (img->h - 1) : 0;
        uint8_t *row = img->px + (size_t)y * img->w * c;
        for (int x = 0; x < img->w; x++) {
            float s = bs_backdrop_shade(base, col[x], fy);
            for (int ch = 0; ch < 3; ch++)
                row[(size_t)x * c + ch] = to_byte(row[(size_t)x * c + ch] * s);
        }
    }
    free(col);
}

void bs_image_bake_foot(bs_image *img, float alpha)
{
    int c = img->channels;
    for (int y = 0; y < img->h; y++) {
        float s = 1 - alpha * ((float)y + 0.5f) / (float)img->h;
        uint8_t *row = img->px + (size_t)y * img->w * c;
        for (int x = 0; x < img->w; x++)
            for (int ch = 0; ch < 3; ch++)
                row[(size_t)x * c + ch] = to_byte(row[(size_t)x * c + ch] * s);
    }
}

void bs_image_fill_gradient(bs_image *img, const uint8_t top[3], const uint8_t bottom[3])
{
    int c = img->channels;
    for (int y = 0; y < img->h; y++) {
        float t = img->h > 1 ? (float)y / (img->h - 1) : 0;
        uint8_t rgb[3];
        for (int ch = 0; ch < 3; ch++)
            rgb[ch] = to_byte(top[ch] + (bottom[ch] - top[ch]) * t);
        for (int x = 0; x < img->w; x++) {
            uint8_t *p = img->px + ((size_t)y * img->w + x) * c;
            memcpy(p, rgb, 3);
            if (c == 4)
                p[3] = 255;
        }
    }
}

int bs_image_mip_levels(int w, int h)
{
    int levels = 1;
    for (int d = w > h ? w : h; d > 1; d /= 2)
        levels++;
    return levels;
}

size_t bs_image_mip_offset(int w, int h, int level)
{
    size_t off = 0;
    for (int l = 0; l < level; l++) {
        size_t lw = w >> l > 0 ? (size_t)(w >> l) : 1, lh = h >> l > 0 ? (size_t)(h >> l) : 1;
        off += lw * lh * 4;
    }
    return off;
}

int bs_image_add_mips(bs_image *img)
{
    int levels = bs_image_mip_levels(img->w, img->h);
    img->px = bs_xrealloc(img->px, bs_image_mip_offset(img->w, img->h, levels));
    for (int l = 1; l < levels; l++) {
        int sw = img->w >> (l - 1) > 0 ? img->w >> (l - 1) : 1, sh = img->h >> (l - 1) > 0 ? img->h >> (l - 1) : 1;
        int dw = sw / 2 > 0 ? sw / 2 : 1, dh = sh / 2 > 0 ? sh / 2 : 1;
        const uint8_t *src = img->px + bs_image_mip_offset(img->w, img->h, l - 1);
        uint8_t *dst = img->px + bs_image_mip_offset(img->w, img->h, l);
        for (int y = 0; y < dh; y++) {
            const uint8_t *r0 = src + (size_t)(2 * y) * sw * 4;
            const uint8_t *r1 = src + (size_t)(2 * y + 1 < sh ? 2 * y + 1 : 2 * y) * sw * 4;
            for (int x = 0; x < dw; x++) {
                size_t x0 = (size_t)(2 * x) * 4, x1 = (size_t)(2 * x + 1 < sw ? 2 * x + 1 : 2 * x) * 4;
                const uint8_t *q[4] = {r0 + x0, r0 + x1, r1 + x0, r1 + x1};
                uint8_t *d = dst + ((size_t)y * dw + x) * 4;
                unsigned alpha = q[0][3] + q[1][3] + q[2][3] + q[3][3];
                d[3] = (uint8_t)((alpha + 2) / 4);
                /* PL-15: colour weighted by alpha (for opaque pixels the
                 * same as the plain average, to the bit); all four
                 * transparent, the plain average. */
                for (int c = 0; c < 3; c++) {
                    if (alpha) {
                        unsigned sum = 0;
                        for (int k = 0; k < 4; k++)
                            sum += (unsigned)q[k][c] * q[k][3];
                        d[c] = (uint8_t)((sum + alpha / 2) / alpha);
                    } else {
                        d[c] = (uint8_t)((q[0][c] + q[1][c] + q[2][c] + q[3][c] + 2) / 4);
                    }
                }
            }
        }
    }
    return levels;
}
