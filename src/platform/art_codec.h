/*
 * Image files for the Artwork Pipeline and the renderer's texture loader:
 * decoding JPEG (libjpeg, scaled while decoding), WebP and PNG, and writing
 * JPEG and PNG variants. Thread-safe (no shared state); call from worker
 * threads, never the loop.
 */
#ifndef BS_PLATFORM_ART_CODEC_H
#define BS_PLATFORM_ART_CODEC_H

#include <stdbool.h>
#include <stddef.h>

#include "platform/art_image.h"
#include "platform/art_io.h"

/* The largest image decoded (PL-6): a header saying more than this many
 * pixels a side, or in all, is refused before anything that size is
 * allocated ("too large" in the error), like any other bad image. For a
 * JPEG the header's size counts, whatever it is scaled to. */
#define BS_IMAGE_MAX_SIDE 16384
#define BS_IMAGE_MAX_PIXELS (64LL * 1024 * 1024)

/* Decodes a JPEG, WebP or PNG held in memory (the format is sniffed).
 * JPEGs are scaled down while decoding (libjpeg's 1/8 steps) to the
 * smallest size still at least min_w x min_h; pass 0, 0 for full size.
 * JPEGs come out RGB (a CMYK JPEG is converted); PNG and WebP RGBA when
 * they have alpha, else RGB. false + *error (a short phrase, malloc'd)
 * when it isn't a readable image: not one of the three, too large (above),
 * corrupt, or cut short (a JPEG too, which libjpeg would fill with grey). */
bool bs_image_decode(const unsigned char *data, size_t len, int min_w, int min_h, bs_image *out, char **error);

/* For the texture loader, with bytes the art store read (ticket 37b): the
 * image's own size goes to `fit` (if any), which says the smallest size it
 * may be decoded at (a JPEG then scales while decoding, as above; PNG and
 * WebP come out full size), and `rgba` decodes a JPEG straight to opaque
 * RGBA. With `ns` (art_io.h, ticket 37), the decode's steady-clock ns are
 * added to ns[BS_ART_IO_DECODE]; nothing else changes. */
typedef struct bs_image_want {
    void (*fit)(void *ctx, int w, int h, int *min_w, int *min_h);
    void *ctx;
    bool rgba;
    uint64_t *ns; /* NULL, or BS_ART_IO_STAGES of them */
} bs_image_want;
bool bs_image_decode_as(const unsigned char *data, size_t len, const bs_image_want *want, bs_image *out, char **error);
/* A JPEG's or PNG's size from its header, without decoding it. false if
 * it isn't one or the header is cut short. */
bool bs_image_peek_size(const unsigned char *data, size_t len, int *w, int *h);

/* Encodes `img` as a JPEG (RGB; any alpha is dropped) or a PNG (RGB or
 * RGBA) into one malloc'd buffer (free it). false + *error on failure,
 * *data NULL. */
bool bs_image_encode_jpeg(const bs_image *img, int quality, unsigned char **data, size_t *len, char **error);
bool bs_image_encode_png(const bs_image *img, unsigned char **data, size_t *len, char **error);
/* Writes bytes to `path` through a temporary file renamed into place, so a
 * reader never sees half a file. Not synced. false + *error on failure. */
bool bs_image_write_bytes(const char *path, const unsigned char *data, size_t len, char **error);

#endif
