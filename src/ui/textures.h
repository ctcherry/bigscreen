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
 *     poster decodes at 240x360, 300x450 as one of Search's results; at
 *     4K at full size). Full-size backdrops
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
#include "ui/texture_rules.h"

/* Resident textures, at most, at 1080p: about 400 posters (240x360 with
 * mipmaps, 0.45 MB; Search's few results 300x450, 0.69 MB); a backdrop
 * is 8 MB. Scaled with the framebuffer's
 * area up to twice this at 4K (about 200 full-size posters, 1.8 MB).
 * Outside this cap (UR-16): dropped textures pooled for reuse, at most 16
 * and 24 MB at 1080p (4x at 4K; textures.c's POOL_CAP_1080P); the decoded
 * art waiting for upload (CPU memory, its own cap); the staging buffers
 * (16 MB for loop uploads, 32 MB for the upload thread); and, outside
 * this file, the glyph atlas (4 MB) and gfx.c's premix target (8 MB). */
#define BS_TEXTURES_MAX_MB 192
#define BS_ART_FADE_MS 300.0

typedef struct bs_texture {
    unsigned id; /* GL texture */
    int w, h;
    double ready_ms; /* monotonic ms it was uploaded: art fades in from then */
} bs_texture;

typedef struct bs_textures bs_textures;

struct bs_art_store;

/* art_dir may be NULL (no art: get always returns NULL). The loaders read
 * the art through `store` (art_store.h, ticket 37b); NULL = the files in
 * art_dir. */
bs_textures *bs_textures_create(const char *art_dir, struct bs_art_store *store);
void bs_textures_destroy(bs_textures *tc);

const bs_texture *bs_textures_get(bs_textures *tc, const char *handle, bs_art_variant variant);
/* bs_textures_get for a card's art (cards.c), counted for --bench: cards
 * drawn without their art, and how long a card's art took. */
const bs_texture *bs_textures_get_card(bs_textures *tc, const char *handle, bs_art_variant variant);
void bs_textures_prefetch(bs_textures *tc, const char *handle, bs_art_variant variant);
/* The calls above and below decode art for the box its variant is drawn
 * in (a card file as the grids' and Home's cards). The _fit calls name
 * the box (texture_rules.h's bs_fit_kind): Search's results pass
 * BS_FIT_SEARCH_CARD for their larger posters (UR-15). The fit kind is
 * part of the key, so the same handle in a grid and in Search has two
 * entries, each at its own size. While Search's own isn't on the GPU,
 * bs_textures_get_card_fit draws the grids' copy if that one is, and its
 * own takes over without a second fade-in. */
const bs_texture *bs_textures_get_card_fit(bs_textures *tc, const char *handle, bs_art_variant variant,
                                           bs_fit_kind fit);
void bs_textures_ask_fit(bs_textures *tc, const char *handle, bs_art_variant variant, bs_fit_kind fit);
void bs_textures_prefetch_fit(bs_textures *tc, const char *handle, bs_art_variant variant, bs_fit_kind fit);
void bs_textures_prefetch_near_fit(bs_textures *tc, const char *handle, bs_art_variant variant, bs_fit_kind fit);
/* Whether painters prefetch by direction (prefetch_rules.h; ticket 31):
 * by default on framebuffers up to about 1080p, a fixed margin above
 * (BIGSCREEN_EXP_PREFETCH=1 or 0 forces it). About a screen ahead the way
 * they scroll, a
 * slot behind, the art in view asked for first from the leading edge
 * (bs_textures_ask). Then prefetches use spare capacity only: none starts
 * while art on screen waits, visible loads go ahead of queued prefetches
 * and keep a loader slot, uploads take art on screen first, loads that
 * left the window are cancelled and decoded prefetches that left it
 * dropped, and prefetches make room in the resident cap only by evicting
 * art nobody wanted in the last second (and use at most half the decoded
 * cap). Otherwise a fixed margin either side. */
bool bs_textures_directed(const bs_textures *tc);
/* Directed, with BIGSCREEN_EXP_PREFETCH_TIERS: art about to scroll in
 * (prefetch_rules.h's near slots), loaded and uploaded after the art in
 * view and before the deeper prefetches (bs_textures_prefetch), even
 * while art on screen waits; a deep prefetch not started yet makes way
 * for it, and one loader is kept for visible and near art. Otherwise
 * bs_textures_prefetch. */
void bs_textures_prefetch_near(bs_textures *tc, const char *handle, bs_art_variant variant);
/* Directed: art about to be drawn this frame, asked for first in the order
 * it should load and upload (the leading edge first); bs_textures_get then
 * draws it. */
void bs_textures_ask(bs_textures *tc, const char *handle, bs_art_variant variant);

/* For --bench, per phase: the counts so far. */
typedef struct bs_textures_counts {
    size_t cards_shown;      /* cards that came on screen, art or not */
    size_t cards_bare;       /* of them, without their art (its file there, not loaded yet) */
    size_t card_frames_bare; /* card draws without art, frame by frame */
    size_t cards_ready;      /* card art ready while on screen: the latency samples so far */
    double upload_max_ms;    /* the most one animating frame's texture work took on the loop, since the last read */
    double upload_max_any_ms; /* the same for any frame (idle, between frames) */
    /* Ticket 39, the frames after the playback screen goes (the first 60
     * of each return; uploads on the loop only): */
    size_t returns, return_frames; /* returns so far, and their frames */
    size_t return_makes;           /* new storage made in them so far */
    double return_make_max_ms;     /* the slowest of it, since the last read */
    double return_frame_max_ms;    /* the most one of them spent on texture work, since the last read */
    double return_storage_ms;      /* storage made before a first frame back, the most since the last read; -1 none */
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

/* Ticket 39: the playback screen came up over the screens beneath (true)
 * or went (false). Up: the art the last frame showed stays on the GPU
 * until it goes (BIGSCREEN_EXP_PIN_COVERED=0: it may be evicted as
 * usual). Gone: with uploads on the loop, storage of the size of that
 * backdrop goes into the pool now, before the first frame back, so
 * nothing on those frames waits for the driver to allocate one, and the
 * driver's first allocation since playback happens there
 * (BIGSCREEN_EXP_RETURN_STORAGE=0: not). New storage in the next frames
 * is logged with what it was for. Returns the ms it took. */
double bs_textures_cover(bs_textures *tc, bool covered);
/* Ticket 57: the first frame is on screen (the loop calls it once, after
 * its swap). With uploads on the loop, storage of the size Home's first
 * poster and landscape cards are decoded at on this framebuffer, with
 * their mip chains, is made now and pooled, so their uploads take it
 * rather than make the driver's first storage of that size on a frame
 * (BIGSCREEN_EXP_FIRST_STORAGE=0: not). Logged, and so is each kind's
 * first upload: that storage taken, or new storage made. */
void bs_textures_first_frame_shown(bs_textures *tc);
/* The Artwork Pipeline (may be NULL): a texture bs_textures_get finds
 * missing (on screen, its file not made yet) asks it to hurry that handle
 * (bs_artwork_hurry), at most once a second each, so on a cold cache the
 * art on screen comes before the hundreds of off-screen jobs a sync queues
 * (ticket 29). Prefetched textures don't hurry, nor does one whose file is
 * there but won't read or decode (logged once instead: hurrying would not
 * make it again). */
void bs_textures_set_artwork(bs_textures *tc, bs_artwork *artwork);
/* The Artwork Pipeline wrote this handle's files. */
void bs_textures_art_ready(bs_textures *tc, const char *handle);

#endif
