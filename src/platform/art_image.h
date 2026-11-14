/*
 * The Artwork Pipeline's pure pixel work: resizing, cropping, blurring and
 * baking the backdrop's dimming into the pixels. No files, codecs, threads
 * or GL, so tests/platform/ checks it directly.
 *
 * Images are 8-bit, tightly packed, top row first, with 3 (RGB) or 4
 * (RGBA, straight alpha) channels.
 */
#ifndef BS_PLATFORM_ART_IMAGE_H
#define BS_PLATFORM_ART_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct bs_image {
    int w, h;
    int channels; /* 3 or 4 */
    uint8_t *px;  /* w * h * channels bytes; NULL = empty */
} bs_image;

/* A zeroed image (aborts on out of memory). */
bs_image bs_image_new(int w, int h, int channels);
void bs_image_free(bs_image *img);

/* The largest size with the same aspect that fits in max_w x max_h,
 * never larger than w x h (no upscaling), at least 1 x 1. */
void bs_image_fit_size(int w, int h, int max_w, int max_h, int *out_w, int *out_h);

/* Resampled to w x h with a triangle filter that widens when shrinking, so
 * downscaling averages every source pixel (no aliasing) and upscaling is
 * bilinear. Keeps the channel count. With alpha, colour is weighted by it,
 * so transparent pixels' colour doesn't bleed into the edges (where all
 * the pixels summed are transparent, colour is the plain average). */
bs_image bs_image_resize(const bs_image *src, int w, int h);
/* Crops the centre to w:h, then resizes to w x h ("cover"). */
bs_image bs_image_cover(const bs_image *src, int w, int h);

/* Three box-blur passes of the given radius (close to a Gaussian), in
 * place. Radius 0 does nothing. Edges clamp. */
void bs_image_blur(bs_image *img, int radius);

/* The fanart backdrop's look, baked in so the GPU draws it as-is (spec,
 * GPU headroom): dimmed overall to `base`, and darkened further toward the
 * left (where text sits) and the bottom (where rows sit). */
void bs_image_bake_backdrop(bs_image *img, float base);
/* The landscape card's foot shade (cards.c drew it over the art every
 * frame): black from 0 at the top to `alpha` at the bottom, blended over,
 * so each row is multiplied by 1 - alpha * (y + 0.5) / h. */
void bs_image_bake_foot(bs_image *img, float alpha);
/* The darkening factor bs_image_bake_backdrop applies at (x, y), for tests
 * and for anything that must match it. */
float bs_backdrop_shade(float base, float fx, float fy);

/* GL's mip chain for a w x h image: level l is max(1, w >> l) by
 * max(1, h >> l), down to 1 x 1, so this many levels. */
int bs_image_mip_levels(int w, int h);
/* Where level `level` starts in a chain of RGBA levels laid end to end,
 * in bytes (the chain's size for level == bs_image_mip_levels). */
size_t bs_image_mip_offset(int w, int h, int level);
/* Appends the mip levels after an RGBA image's pixels (px grows to the
 * whole chain), each a 2x2 box average of the one before (rounded; at an
 * odd edge the last row or column is left out, at a size of 1 it is
 * repeated; colour weighted by alpha, as for bs_image_resize), so the
 * renderer needn't make them on the GPU. Returns bs_image_mip_levels. */
int bs_image_add_mips(bs_image *img);

/* A vertical gradient from `top` to `bottom` (RGB), for generated cards. */
void bs_image_fill_gradient(bs_image *img, const uint8_t top[3], const uint8_t bottom[3]);

#endif
