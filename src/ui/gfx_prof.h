/*
 * Per-layer GPU time, a dev measurement (gfx.h includes this): GL timestamp
 * queries after gfx.c's draws, for `--bench` with BIGSCREEN_BENCH_LAYERS,
 * and the upload thread's batches' GPU spans. Nothing is timed unless
 * bs_gfx_prof_enable has been called.
 */
#ifndef BS_UI_GFX_PROF_H
#define BS_UI_GFX_PROF_H

#include <stdbool.h>

/* ---- Per-layer GPU time (dev only: `--bench` with BIGSCREEN_BENCH_LAYERS=1) ----
 * GL timestamp queries after every draw, each draw attributed to a layer:
 * worked out from what is drawn (a full-canvas image is the backdrop, a
 * gradient or soft rect a scrim, glyphs text, the focus ring the ring,
 * other shapes and art the cards), unless the renderer names the layer
 * (the rail, the overlay). While profiling, a layer change
 * flushes, so the batching is a little finer than without. */
typedef enum bs_gfx_layer {
    BS_GFX_LAYER_UPLOAD,   /* art uploads before drawing */
    BS_GFX_LAYER_CLEAR,
    BS_GFX_LAYER_BACKDROP,
    BS_GFX_LAYER_SCRIM,    /* full-screen gradients and scrims */
    BS_GFX_LAYER_CARDS,    /* shapes and art */
    BS_GFX_LAYER_TEXT,
    BS_GFX_LAYER_RING,
    BS_GFX_LAYER_RAIL,     /* the rail and the toast */
    BS_GFX_LAYER_PREMIX,   /* a cross-fade mixed at the images' size (base pass) */
    BS_GFX_LAYER_OVERLAY,
    /* Finer, with BIGSCREEN_BENCH_LAYERS=2 (ticket 42); at 1 each is
     * counted in the layer named after it. */
    BS_GFX_LAYER_BASE_EDGE, /* backdrop: the base pass's cells along the layers' edges */
    BS_GFX_LAYER_STANDIN,   /* backdrop: a base pass with a blurred image (the stand-in) */
    BS_GFX_LAYER_ART,       /* cards: art images */
    BS_GFX_LAYER_ICONS,     /* cards: icon masks */
    /* Not drawn by the frame: the upload thread's batches' GPU time that
     * overlaps the frame's (path A; the frame may wait for it). */
    BS_GFX_LAYER_UPTHREAD,
    BS_GFX_LAYER_COUNT,
    BS_GFX_LAYER_AUTO = -1,
} bs_gfx_layer;

extern const char *const bs_gfx_layer_names[BS_GFX_LAYER_COUNT];

/* The layers BIGSCREEN_BENCH_LAYERS=1 reports; =2 reports them all. */
#define BS_GFX_LAYER_COARSE (BS_GFX_LAYER_OVERLAY + 1)

/* Turns the timestamps on (bench.c, at start-up): level 1 the coarse
 * layers, 2 the finer ones too. */
void bs_gfx_prof_enable(int level);
int bs_gfx_prof_level(void);
bool bs_gfx_prof_enabled(void);
/* Names the layer of what is drawn next; BS_GFX_LAYER_AUTO goes back to
 * working it out. No-op unless profiling. */
void bs_gfx_prof_layer(bs_gfx_layer layer);
/* Around a frame (bench.c's frame hooks); `tag` comes back with the
 * results. */
void bs_gfx_prof_frame_begin(int tag);
void bs_gfx_prof_frame_end(void);
/* Calls `cb` for every finished frame whose results are in, with its tag
 * and the GPU ms per layer. */
void bs_gfx_prof_poll(void (*cb)(void *ctx, int tag, const double ms[BS_GFX_LAYER_COUNT]), void *ctx);
/* True once profiling is on; any thread. */
bool bs_gfx_prof_spans_wanted(void);
/* From the upload thread (any thread): one batch's GPU span, GL
 * timestamps in ns, and its CPU span (bs_mono_ms), including the wait. */
void bs_gfx_prof_upload_span(unsigned long long gpu0, unsigned long long gpu1, double cpu0, double cpu1);
/* Batch k's CPU span (the k-th since the start), for the bench's trace;
 * false if it hasn't happened yet or was overwritten (64 are kept). */
bool bs_gfx_prof_upload_span_cpu(unsigned long long k, double *cpu0, double *cpu1);

/* ---- For gfx.c ---- */
/* From begin(): forgets the forced and queued layers, and marks
 * BS_GFX_LAYER_UPLOAD (the art uploads since the frame began). */
void bs_gfx_prof_frame_start(void);
/* A draw was just issued for this layer; nothing unless this frame is
 * timed. */
void bs_gfx_prof_mark(int layer);
/* The same for the queued batch's layer (cards if none was named). */
void bs_gfx_prof_mark_queued(void);
/* The layer of the next quads, given the one gfx.c works out: false when
 * off, or when it is the queued batch's; else the caller draws the queued
 * batch and then calls bs_gfx_prof_set_queued(*layer). */
bool bs_gfx_prof_retag(int auto_layer, int *layer);
void bs_gfx_prof_set_queued(int layer);

#endif
