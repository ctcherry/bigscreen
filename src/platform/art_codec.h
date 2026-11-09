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

/* Decodes a JPEG, WebP or PNG held in memory (the format is sniffed).
 * JPEGs are scaled down while decoding (libjpeg's 1/8 steps) to the
 * smallest size still at least min_w x min_h; pass 0, 0 for full size.
 * JPEGs come out RGB; PNG and WebP RGBA when they have alpha, else RGB.
 * false + *error (a short phrase, malloc'd) when it isn't a readable image. */
bool bs_image_decode(const unsigned char *data, size_t len, int min_w, int min_h, bs_image *out, char **error);
/* The same for a file. */
bool bs_image_load(const char *path, int min_w, int min_h, bs_image *out, char **error);

/* Writes `img` as a JPEG (RGB; any alpha is dropped) or a PNG (RGB or RGBA)
 * to `path`, through a temporary file renamed into place, so a reader never
 * sees half a file. false + *error on failure. */
bool bs_image_write_jpeg(const char *path, const bs_image *img, int quality, char **error);
bool bs_image_write_png(const char *path, const bs_image *img, char **error);

#endif
