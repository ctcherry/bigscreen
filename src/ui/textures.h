/*
 * The renderer's texture cache for art, keyed by image handle and variant
 * (platform/artwork.h). The Screen Model carries handles only; painters ask
 * here for what they draw.
 *
 *   - bs_textures_get: the texture if it's on the GPU, else NULL, and the
 *     cached variant file is loaded. Painters call it only for cards they
 *     draw, and bs_textures_prefetch for rows just out of view, so 2,000
 *     posters never load at once.
 *   - Two loader threads read and decode the variant files, visible ones
 *     first (loads start at bs_textures_end_frame), at the size the art
 *     is drawn on this framebuffer (texture_rules.h: at 1080p a 480x720
 *     poster decodes at 240x360; at 4K at full size). Full-size backdrops
 *     get no mip chain (never drawn smaller). Then either an upload thread
 *     with a second GL context puts them on the GPU through one staging
 *     buffer (Linux's default), or bs_textures_begin_frame (start of each
 *     frame, main thread) and bs_textures_pump (between frames) do, a few
 *     chunks at a time under a budget of CPU plus estimated GPU time
 *     (Windows' default, one GL context; the loaders make the mip levels).
 *     BIGSCREEN_UPLOAD_THREAD=0/1 picks. Each finished load wakes the loop
 *     (bs_ui_wake). Decoded art nobody has asked for in a while is dropped
 *     before its upload, and what waits is capped by bytes.
 *   - A file that isn't there yet (still downloading, or the download
 *     failed) leaves the card's placeholder and, if it's on screen, asks
 *     the Artwork Pipeline to make it first; bs_textures_art_ready, called
 *     when the Artwork Pipeline finishes a handle, makes it look again.
 *   - Textures not wanted lately are dropped once more than
 *     BS_TEXTURES_MAX_MB are resident at 1080p, twice that at 4K (the
 *     files stay on disk).
 *
 * Main thread only, with the GL context current, except the loaders.
 */
#ifndef BS_UI_TEXTURES_H
#define BS_UI_TEXTURES_H

#include <stdbool.h>

#include "platform/artwork.h"

/* Resident textures, at most, at 1080p: about 400 posters (240x360 with
 * mipmaps, 0.45 MB); a backdrop is 8 MB. Scaled with the framebuffer's
 * area up to twice this at 4K (about 200 full-size posters, 1.8 MB). */
#define BS_TEXTURES_MAX_MB 192
#define BS_ART_FADE_MS 300.0

typedef struct bs_texture {
    unsigned id; /* GL texture */
    int w, h;
    double ready_ms; /* monotonic ms it was uploaded: art fades in from then */
} bs_texture;

typedef struct bs_textures bs_textures;

/* art_dir may be NULL (no art: get always returns NULL). */
bs_textures *bs_textures_create(const char *art_dir);
void bs_textures_destroy(bs_textures *tc);

const bs_texture *bs_textures_get(bs_textures *tc, const char *handle, bs_art_variant variant);
/* bs_textures_get for a card's art (cards.c), counted for --bench: cards
 * drawn without their art, and how long a card's art took. */
const bs_texture *bs_textures_get_card(bs_textures *tc, const char *handle, bs_art_variant variant);
void bs_textures_prefetch(bs_textures *tc, const char *handle, bs_art_variant variant);

/* For --bench, per phase: the counts so far. */
typedef struct bs_textures_counts {
    size_t cards_bare;       /* cards that came on screen without their art (its file there, not loaded yet) */
    size_t card_frames_bare; /* card draws without art, frame by frame */
    size_t cards_ready;      /* card art ready while on screen: the latency samples so far */
    double upload_max_ms;    /* the most one animating frame's texture work took on the loop, since the last read */
    double upload_max_any_ms; /* the same for any frame (idle, between frames) */
} bs_textures_counts;
/* Reads them, and starts the upload maxima again. NULL tc: zeros. */
void bs_textures_read_counts(bs_textures *tc, bs_textures_counts *out);
/* Card art latencies (ms from on screen to ready), samples [from, to);
 * writes at most max, returns how many. */
size_t bs_textures_card_latencies(const bs_textures *tc, size_t from, size_t to, double *out, size_t max);

/* Before drawing: takes finished loads and, without the upload thread,
 * uploads for up to budget_ms of CPU plus estimated GPU time (at least
 * one step). */
void bs_textures_begin_frame(bs_textures *tc, double now_ms, double budget_ms);
/* After drawing: starts the loads asked for while drawing (visible first)
 * and drops far-off textures over the cap. */
void bs_textures_end_frame(bs_textures *tc);
/* Loads finished but not uploaded yet: the loop should draw again (or,
 * pumping, call bs_textures_pump). */
bool bs_textures_uploads_pending(bs_textures *tc);
/* Uploads go on between frames (unless BIGSCREEN_UPLOAD_PUMP=0):
 * bs_textures_pump takes finished loads and uploads under budget_ms
 * without drawing (glFlush, no swap); true if art drawn in the last frame
 * became ready, so a frame is due. */
bool bs_textures_pumping(const bs_textures *tc);
bool bs_textures_pump(bs_textures *tc, double now_ms, double budget_ms);
/* The framebuffer art is drawn on: it is decoded at the size it is drawn
 * at there (texture_rules.h; BIGSCREEN_ART_FIT=0: full size). Before
 * begin_frame, every frame. Art fitted to a smaller one loads again. */
void bs_textures_set_framebuffer(bs_textures *tc, int fb_w, int fb_h);
/* The Artwork Pipeline (may be NULL): a texture bs_textures_get finds
 * missing (on screen, its file not made yet) asks it to hurry that handle
 * (bs_artwork_hurry), at most once a second each, so on a cold cache the
 * art on screen comes before the hundreds of off-screen jobs a sync queues
 * (ticket 29). Prefetched textures don't hurry. */
void bs_textures_set_artwork(bs_textures *tc, bs_artwork *artwork);
/* The Artwork Pipeline wrote this handle's files. */
void bs_textures_art_ready(bs_textures *tc, const char *handle);

#endif
