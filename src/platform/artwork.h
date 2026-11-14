/*
 * The Artwork Pipeline's platform half (spec module 10): the real Artwork
 * port. Its own static library (bigscreen_artwork), linked only by the
 * binary and the renderer.
 *
 * request() queues a job and returns. Worker threads check the cache, and
 * for what's missing the original is fetched through mediacover with the
 * API key on the network thread (net_curl.h), then decoded (scaled JPEG,
 * WebP, PNG), resized and baked into variants on a worker:
 *
 *   role        variants
 *   poster      card (480x720 JPEG); backdrop fallback if asked
 *   title card  card, generated from the title; backdrop fallback if asked
 *   fanart      backdrop (up to 1920x1080, dimming/gradient baked in) and
 *               card (800x450, for landscape cards at 4K)
 *   clearlogo   logo (PNG with alpha, at most 800x310)
 *
 * The backdrop fallback is the poster (or title card) cover-cropped,
 * blurred and darkened, at 960x540 (blurred, so the upscale doesn't show).
 *
 * Files live in <cache>/art/ named after the handle's key (bs_art_key), so
 * a reader (the renderer's texture cache) finds them through the art store
 * (art_store.h, ticket 37b), which every read, write and check goes
 * through and which may also keep them in one file. They are written
 * through a temporary file and renamed, so a reader never sees half a
 * file. There's no eviction: forget() deletes a handle's files, and once a
 * run keep_only() deletes every file whose handle the catalog no longer
 * names (what a forget missed, PL-8). The cache size is logged at start and
 * after each burst of work. A failed download or decode is logged and
 * nothing else: the card keeps its placeholder. A variant on file that
 * won't decode is made again when the renderer says so (bs_artwork_remake).
 *
 * Memory (PL-1): an original is at most 32 MB, and no download starts while
 * BS_ART_DECODE_WAIT_MAX originals, or BS_ART_DECODE_WAIT_BYTES, wait to be
 * decoded; a worker taking one lets the next download start. So at most
 * that much plus the 4 downloads out (and the two being decoded) is held,
 * however many a cold cache asks for. While downloads are paused for
 * playback, one worker decodes at a time.
 *
 * The queue works in the order asked (a sync asks for every Title's art),
 * except that the renderer hurries the art on screen that isn't made yet
 * (bs_artwork_hurry, ticket 29), which goes first.
 *
 * Each finished handle is queued for the loop (bs_artwork_drain_ready),
 * which tells the renderer to look again; the wake function is called.
 */
#ifndef BS_PLATFORM_ARTWORK_H
#define BS_PLATFORM_ARTWORK_H

#include <stdbool.h>
#include <stddef.h>

#include "core/ports.h"

typedef enum bs_art_variant {
    BS_ART_CARD,     /* poster card or title card (JPEG); a fanart's unbaked 800x450 card before .card2.jpg */
    BS_ART_BACKDROP, /* full-screen backdrop, baked (JPEG) */
    BS_ART_LOGO,     /* clearlogo (PNG) */
    BS_ART_LANDSCAPE, /* landscape fanart card, its foot shade baked (JPEG, .card2.jpg; made
                       * from an old .card.jpg without a download when there is one) */
    BS_ART_VARIANT_COUNT
} bs_art_variant;

#define BS_ART_POSTER_W 480
#define BS_ART_POSTER_H 720
#define BS_ART_LANDSCAPE_W 800
#define BS_ART_LANDSCAPE_H 450
#define BS_ART_BACKDROP_W 1920
#define BS_ART_BACKDROP_H 1080
#define BS_ART_FALLBACK_W 960
#define BS_ART_FALLBACK_H 540
#define BS_ART_LOGO_W 800
#define BS_ART_LOGO_H 310
#define BS_ART_LANDSCAPE_FOOT 0.72f /* the landscape card's foot shade, baked */

#define BS_ART_DECODE_WAIT_MAX 8                /* originals waiting to be decoded, at most... */
#define BS_ART_DECODE_WAIT_BYTES (32u << 20)    /* ...or their bytes: then no download starts */

typedef struct bs_artwork bs_artwork;
struct bs_art_store;

/* Starts a download, like bs_net_submit (net_curl.h): `done` is called
 * exactly once, on any thread, with the response (which it then owns). */
typedef void (*bs_artwork_fetch_fn)(void *ctx, const bs_http_request *request,
                                    void (*done)(void *done_ctx, bs_http_response *response), void *done_ctx);

typedef struct bs_artwork_options {
    const char *art_dir;   /* created if missing */
    /* Where the variants are kept (art_store.h, ticket 37b); NULL = the
     * files in art_dir (a store the pipeline opens and closes itself). */
    struct bs_art_store *store;
    const char *font_path; /* Inter SemiBold, for title cards; may be NULL */
    int workers;           /* decode threads; 0 = 2 */
    /* Downloads; NULL = the network thread. Tests pass their own. */
    bs_artwork_fetch_fn fetch;
    void *fetch_ctx;
} bs_artwork_options;

/* Starts the worker threads. NULL if the art folder can't be made. */
bs_artwork *bs_artwork_create(const bs_artwork_options *options);
/* Starts no more downloads, waits for the workers, then stops the network
 * thread (which cancels downloads in flight). */
void bs_artwork_destroy(bs_artwork *art);

const bs_artwork_port *bs_artwork_port_of(bs_artwork *art);

/* Called (from a worker) when a handle's files are ready. */
void bs_artwork_set_wake(bs_artwork *art, void (*wake)(void));
/* Hands each handle finished since the last call to fn, on the caller's
 * thread. Returns how many. */
size_t bs_artwork_drain_ready(bs_artwork *art, void (*fn)(void *ctx, const char *handle), void *ctx);
/* The renderer's call (ticket 29), not the core's: art on screen now is
 * still missing, so `handle` jumps the queue. Waiting for a worker to
 * check the cache, for a download or for decoding, it moves ahead of
 * everything not hurried (hurried ones keep their order), and the workers
 * check hurried requests before decoding anything; a handle not asked for
 * yet (the sync hasn't run) is remembered, the last 64 of them, and its
 * request is hurried when it comes. Up to 4 downloads run at once, so a
 * hurried one starts as soon as one of those finishes. Any thread. */
void bs_artwork_hurry(bs_artwork *art, const char *handle);
/* The renderer's call: a variant of `handle` is on file but won't read or
 * decode. Every variant of it is deleted and the handle made again, as
 * asked this run, ahead of the rest; once a run per handle, so a file that
 * keeps failing can't loop. Nothing if the core hasn't asked for it this
 * run, or it is queued or in progress already. Any thread. */
void bs_artwork_remake(bs_artwork *art, const char *handle);
/* Blocks until every queued job is done (for tests and headless runs). */
void bs_artwork_wait_idle(bs_artwork *art);
/* What bs_artwork_wait_idle waits for, without waiting (ticket 256: the
 * bench waits for it before its idle phase): true while anything is
 * queued, downloading or being made (downloads held back for playback
 * don't count). `made`, when not NULL: images made so far this run. Any
 * thread. */
bool bs_artwork_busy(bs_artwork *art, size_t *made);

#endif
