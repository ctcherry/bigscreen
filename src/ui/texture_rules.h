/*
 * The texture cache's pure rules (textures.c), with no GL, so tests/ui/
 * can check them:
 *
 *   - the size art is decoded at for the framebuffer it is drawn on: at a
 *     1080p framebuffer a grid or Home poster is drawn at most 224x336, so
 *     a 480x720 file needs only half of it (libjpeg scales while decoding,
 *     by 1/8 steps), and one of Search's 250x375 results five eighths; at
 *     4K the full size;
 *   - which art needs a mip chain (a full-size backdrop is never drawn
 *     smaller than about 1:1);
 *   - dropping decoded art that is no longer wanted before it is uploaded,
 *     and the byte caps on decoded and resident art;
 *   - when the loop's uploads may make a texture's new storage.
 */
#ifndef BS_UI_TEXTURE_RULES_H
#define BS_UI_TEXTURE_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ui/art_boxes.h"

/* What a variant file is drawn as. A card file is a poster (taller than
 * wide) or a landscape fanart card; the backdrop file is full screen (the
 * 960x540 poster fallback is also a landscape card's art); a logo is
 * fitted inside a box. A card file drawn as one of Search's results is
 * BS_FIT_SEARCH_CARD: its posters are larger than the grids' (UR-15), so
 * textures.c keeps it apart from the same handle's BS_FIT_CARD entry. */
typedef enum bs_fit_kind {
    BS_FIT_CARD,
    BS_FIT_BACKDROP,
    BS_FIT_LOGO,
    BS_FIT_SEARCH_CARD,
} bs_fit_kind;

/* The largest each is drawn on the 1920x1080 canvas, from art_boxes.h:
 * the grids' and Home's posters (BS_FIT_CARD), Search's results' posters
 * (BS_FIT_SEARCH_CARD), Home's landscape card, the playback hold's logo
 * box. Each painter's box is held to its own fit box by
 * tests/ui/test_art_boxes.c. Only Search's few results pay for its larger
 * box (300x450 for a 480x720 poster at 1080p); the grids' posters decode
 * at 240x360, as before UR-15. */
#define BS_FIT_POSTER_W BS_ART_BOX_GRID_POSTER_W
#define BS_FIT_POSTER_H BS_ART_BOX_GRID_POSTER_H
#define BS_FIT_SEARCH_POSTER_W BS_ART_BOX_SEARCH_POSTER_W
#define BS_FIT_SEARCH_POSTER_H BS_ART_BOX_SEARCH_POSTER_H
#define BS_FIT_LANDSCAPE_W 420.0f
#define BS_FIT_LANDSCAPE_H 236.0f
#define BS_FIT_LOGO_W 760.0f
#define BS_FIT_LOGO_H 280.0f
#define BS_FIT_FALLBACK_W 960 /* the poster's fallback backdrop (artwork.h) */
#define BS_FIT_MARGIN 1.05f /* a little over the drawn size, so it never magnifies */

/* The smallest size an img_w x img_h file of this kind may be decoded at
 * and still be drawn sharp on an fb_w x fb_h framebuffer (canvas fitted
 * inside, backdrops to the edges); never more than the file. A degenerate
 * framebuffer gives the full size. */
void bs_fit_min_size(bs_fit_kind kind, int img_w, int img_h, int fb_w, int fb_h, int *min_w, int *min_h);

/* libjpeg's choice: the smallest M/8 (1..8) whose ceil(w*M/8) x
 * ceil(h*M/8) covers min_w x min_h; 8 if none smaller does. */
int bs_fit_jpeg_scale(int w, int h, int min_w, int min_h);

/* The size an img_w x img_h JPEG of this kind is decoded at on an
 * fb_w x fb_h framebuffer: libjpeg's M/8 scale (bs_fit_jpeg_scale), each
 * side rounded up as libjpeg does; the file's size unfitted (fit false).
 * Ticket 57 pre-makes storage of this size for the first cards. */
void bs_fit_decoded_size(bs_fit_kind kind, int img_w, int img_h, int fb_w, int fb_h, bool fit, int *w, int *h);

/* Whether a texture made from a file of this kind and stored width needs
 * mip levels: everything is drawn smaller than its size somewhere but a
 * full-size backdrop (wider than the 960x540 fallback, which is also a
 * landscape card's art). */
bool bs_fit_needs_mips(bs_fit_kind kind, int stored_w);

/* RGBA8 bytes of a w x h texture, with its mip chain or without. */
size_t bs_fit_texture_bytes(int w, int h, bool mips);

/* Decoded art waiting for its upload is dropped (back to "load when
 * asked") once no painter has asked for it for keep_frames frames. */
bool bs_fit_stale(uint64_t frame, uint64_t last_wanted, uint64_t keep_frames);

/* A byte cap set for a 1080p framebuffer, for this one: scaled by the
 * framebuffer's area over 1080p's (fitted art grows with it, up to the
 * file's size), from 1 up to max_factor. A degenerate framebuffer counts
 * as 1080p. */
size_t bs_fit_scale_cap(size_t cap_1080p, int fb_w, int fb_h, double max_factor);

/* Of n textures ordered first to drop first, with their sizes, how many to
 * drop to bring `total` bytes to at most `cap`. */
size_t bs_fit_over_cap(size_t total, size_t cap, const size_t *bytes, size_t n);

/* Loop uploads, the budget held for each step: whether a frame's step may
 * make a texture's new storage, given the ms the frame has spent (CPU plus
 * the GPU estimate) and the storage's measured estimate. As the frame's
 * first step: if under a quarter of the budget is spent (storage costlier
 * than the budget is spread out by the caller). As a later step: if the
 * estimate (the caller's median of recent ones) fits what is left. First-step-only
 * allowed one texture a frame, about 50 a second, so a first pass down the
 * Movies grid at the key repeat (16 rows of 7, 112 posters a second) left
 * about 300 cards without art in --bench's movies-grid phase. */
bool bs_fit_may_make_storage(bool first_step, double spent_ms, double budget_ms, double make_ms);

/* The median of n values (n at most 16; 0 if none), without changing
 * them: the later-step estimate of new storage, so the odd slow one (a
 * driver allocation, 3-6 ms under Mesa) doesn't shut later steps out for
 * the next dozen textures the way it lifts a running mean. */
double bs_fit_median(const double *v, size_t n);

/* A pump between frames that took no finished load, retired no upload
 * frame and took no upload step, with no upload fence out, can do nothing
 * more until a frame (which moves the resident cap's room and storage's
 * turn) or a loader's result: it is blocked, and uploads stop counting as
 * pending (UL-9, UR-4). A fence still out signals by itself, so it is no
 * block. */
/* Whether art decoded at have_w wide from a stored_w x stored_h file (fitted
 * smaller: `reduced`) is too small for a fb_w x fb_h framebuffer: it was
 * fitted while the framebuffer was smaller, and loads again (UR-5). */
bool bs_fit_too_small(bs_fit_kind kind, int stored_w, int stored_h, bool reduced, int have_w, int fb_w, int fb_h);

bool bs_fit_pump_blocked(bool progressed, int fences_out);

#endif
