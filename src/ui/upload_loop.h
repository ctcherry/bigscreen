/*
 * Art uploads on the loop thread (one GL context: Windows' default, and
 * Linux without a surfaceless EGL context). An image goes up a chunk of
 * rows at a time through a 16 MB staging ring; each frame's chunks end in
 * a fence, and an image is finished (may be drawn) only when the fence
 * after its last chunk has signalled. The cache decides which image is
 * next and whether the budget allows a step (textures.c, texture_sched.h);
 * this file does the steps, times them and keeps the estimates the cache
 * budgets with.
 *
 * Loop thread only, GL context current.
 */
#ifndef BS_UI_UPLOAD_LOOP_H
#define BS_UI_UPLOAD_LOOP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ui/texture_load.h"
#include "ui/texture_pool.h"
#include "ui/textures_stats.h"

typedef struct bs_upload_loop bs_upload_loop;

bs_upload_loop *bs_upload_loop_create(bs_texture_pool *pool, bs_textures_stats *stats);
/* Deletes its fences, queries and ring. Images part way or awaiting their
 * fence stay the caller's (their textures and pixels are not touched). */
void bs_upload_loop_destroy(bs_upload_loop *u);

/* What the steps cost, measured as they run (priors until then). */
typedef struct bs_upload_costs {
    double cpu_ms_per_mib; /* a chunk's staging and copy call */
    double gpu_ms_per_mib; /* the chunks' GPU time (GL timestamps) */
    double make_ms;        /* new storage: the running estimate */
    double make_recent_ms; /* the median of the last 8 (make_ms until there are any) */
    double first_ms;       /* a texture's first chunk beyond the others */
    uint64_t made_frame;   /* frame + 1 new storage was last made; 0 = never */
} bs_upload_costs;
const bs_upload_costs *bs_upload_loop_costs(const bs_upload_loop *u);

/* -- Report what finished -- */

/* Checks the oldest frames' fences (at most `max` frames): the images
 * whose last chunk went in a frame that has signalled, linked by ->next,
 * or NULL; *frames is how many frames retired (a frame can retire with no
 * image finished in it). They are complete on the GPU. */
bs_texture_load *bs_upload_loop_retire(bs_upload_loop *u, int max, int *frames);

/* -- Say whether a step is possible -- */

/* An image is part way up: started, with chunks left. */
bool bs_upload_loop_busy(const bs_upload_loop *u);
/* Frames whose fence has not signalled yet (0 to 8). */
int bs_upload_loop_fences_out(const bs_upload_loop *u);
/* Whether a frame of steps can begin now: a fence slot is free (fewer
 * than 8 out) and the staging ring exists (made at the first call).
 * *no_ring is set when the ring could not be made (logged once): nothing
 * can ever upload. */
bool bs_upload_loop_can_begin(bs_upload_loop *u, bool *no_ring);
/* Whether textures get immutable storage here (GL 4.2 or
 * GL_ARB_texture_storage): only then are pooled textures reused and
 * storage made ahead. Known from create on. */
bool bs_upload_loop_has_storage(const bs_upload_loop *u);

/* -- Step under a budget -- */

/* Between begin and end the caller starts images and copies chunks while
 * its budget lasts. begin opens the frame's fence slot and GPU timestamp;
 * end closes them (a fence only if a chunk went) and unbinds the pixel
 * buffer. */
void bs_upload_loop_begin(bs_upload_loop *u);
void bs_upload_loop_end(bs_upload_loop *u);
/* The frame's estimated GPU time so far, ms: its bytes at gpu_ms_per_mib. */
double bs_upload_loop_frame_gpu_ms(const bs_upload_loop *u);

/* Whether storage of this image's size is in the pool (no new storage). */
bool bs_upload_loop_pooled(const bs_upload_loop *u, const bs_texture_load *load);
/* Start an image: its texture, from the pool or new, for every level.
 * `frame` is the cache's frame number. Returns true if it made new
 * storage (and updates the storage estimates); *ms is what the step took.
 * The image is then the one part way (busy). */
bool bs_upload_loop_start(bs_upload_loop *u, bs_texture_load *load, uint64_t frame, double *ms);

/* This frame's chunk size, worked out once a frame: what the measured
 * CPU and GPU time a MB fit in 0.5 ms or a quarter of the budget, 32 to
 * 256 KB. */
size_t bs_upload_loop_chunk_bytes(const bs_upload_loop *u, double budget_ms);
/* The bytes to copy next: `chunk`, or when a step has been taken this
 * frame and `chunk` is not expected to fit in left_ms (a first chunk
 * costs more), as many as do; 0 if that is under 32 KB (stop for this
 * frame). */
size_t bs_upload_loop_fit_chunk(const bs_upload_loop *u, size_t chunk, double left_ms, bool stepped);

typedef enum bs_upload_chunk {
    BS_UPLOAD_RING_FULL, /* nothing copied: the frames still on the GPU hold the ring */
    BS_UPLOAD_MORE,      /* copied; the image has chunks left */
    BS_UPLOAD_LAST,      /* copied its last chunk: no longer busy; its pixels are done with (the
                          * caller frees them); bs_upload_loop_retire reports it once this frame's
                          * fence signals */
} bs_upload_chunk;
/* Copies the next rows of the image part way, at most max_bytes (at least
 * a row). *done is the image when the result is BS_UPLOAD_LAST. */
bs_upload_chunk bs_upload_loop_chunk(bs_upload_loop *u, size_t max_bytes, bs_texture_load **done);

/* -- Storage made ahead of need (tickets 41, 57) -- */

/* Storage of w x h with `levels` levels, a pixel written into each so a
 * lazy driver allocates now, put in the pool. Returns its id (0 = no
 * immutable storage here: nothing made); *ms is what making it took. */
unsigned bs_upload_loop_premake(bs_upload_loop *u, int w, int h, int levels, double *ms);

#endif
