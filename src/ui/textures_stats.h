/*
 * What the texture cache measures about itself: for the exit log and for
 * --bench (bench.c reads bs_textures_counts each phase). Nothing in the
 * cache reads a number back from here to decide anything: the struct is
 * opaque so that stays true.
 *
 * Loop thread only, except bs_textures_stats_batch and
 * bs_textures_stats_made, which the upload thread calls when it is the
 * one uploading (one path runs in a process; the totals are read after
 * that thread has ended). The cache keeps the batch counts under its lock.
 */
#ifndef BS_UI_TEXTURES_STATS_H
#define BS_UI_TEXTURES_STATS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ui/textures.h"

typedef struct bs_textures_stats bs_textures_stats;

/* Plain counts for the exit log. */
typedef enum bs_tstat {
    BS_TSTAT_EVICTED,      /* dropped off screen over the resident cap, or for a prefetch's room */
    BS_TSTAT_EVICTED_SOON, /* of them, prefetched art evicted in the window */
    BS_TSTAT_MISSING,      /* loads that found no file */
    BS_TSTAT_BAD_FILES,    /* loads that found a file that won't read or decode */
    BS_TSTAT_DROPPED,      /* decoded art dropped unwanted before its upload */
    BS_TSTAT_DROPPED_SOON, /* of it, prefetches that left the window */
    BS_TSTAT_CANCELLED,    /* prefetch loads cancelled before they started */
    BS_TSTAT_SOON_HELD,    /* frames a prefetch waited for room in the caps */
    BS_TSTAT_LOOP_UPLOADS, /* images finished on the loop */
    BS_TSTAT_COUNT
} bs_tstat;

/* What a single step on the loop thread can cost. */
typedef enum bs_tstep {
    BS_TSTEP_HANDOFF, /* finished loads taken, and decoded art pruned */
    BS_TSTEP_RETIRE,  /* fences checked, textures made ready */
    BS_TSTEP_MAKE,    /* a texture with new storage */
    BS_TSTEP_REUSE,   /* a texture from the pool */
    BS_TSTEP_FIRST,   /* the first chunk into a texture (where a driver may allocate lazily) */
    BS_TSTEP_CHUNK,   /* any later chunk */
    BS_TSTEP_COPY,    /* of a chunk: the copy into the staging buffer */
    BS_TSTEP_SUB,     /* of a chunk: glTexSubImage2D */
    BS_TSTEP_FREE,    /* uploaded art's pixels freed */
    BS_TSTEP_COUNT
} bs_tstep;

/* Frames with upload work, by the budget they had. */
typedef enum bs_tframe { BS_TFRAME_ANIMATING, BS_TFRAME_IDLE, BS_TFRAME_PUMP, BS_TFRAME_COUNT } bs_tframe;

bs_textures_stats *bs_textures_stats_create(void);
void bs_textures_stats_destroy(bs_textures_stats *st);

void bs_textures_stats_count(bs_textures_stats *st, bs_tstat what, size_t n);
/* The resident and decoded bytes now, for the peaks. */
void bs_textures_stats_bytes(bs_textures_stats *st, size_t resident_bytes, size_t decoded_bytes);
void bs_textures_stats_step(bs_textures_stats *st, bs_tstep kind, double ms);

/* New storage was made (either upload path). The pre-makes (the first
 * cards', the return's) are not counted. */
void bs_textures_stats_made(bs_textures_stats *st, double ms);
/* The same on the loop, with what it was for: logged when slow, or in the
 * frames after playback (ticket 41). */
typedef struct bs_textures_made {
    double ms;
    const char *what;     /* "card", "backdrop", "logo", "landscape card" */
    int w, h;
    bool mips;
    const char *why_gone; /* why it wasn't resident ("never on the GPU before", ...) */
    bool was_resident;    /* false = never on the GPU before (no "N frames ago") */
    uint64_t gone_frames; /* frames since it left */
    uint64_t frame;
} bs_textures_made;
void bs_textures_stats_made_for(bs_textures_stats *st, const bs_textures_made *m);

/* One frame's (or pump's) texture work on the loop is done; it made new
 * storage if bs_textures_stats_made was called since the last call. */
void bs_textures_stats_frame(bs_textures_stats *st, bs_tframe kind, double took_ms, double budget_ms, uint64_t frame);
/* The loop's upload steps of a frame alone (the "frames uploading" line). */
void bs_textures_stats_loop_frame(bs_textures_stats *st, double took_ms);
/* An upload thread batch of n images. */
void bs_textures_stats_batch(bs_textures_stats *st, size_t n, double ms);

/* Art drawn in the last frame became ready, `ms` after it was first asked
 * for without being ready if `waited`. */
void bs_textures_stats_ready(bs_textures_stats *st, bool waited, double ms, bool card);
/* A card draw (bs_textures_get_card): it came on screen this frame; it was
 * drawn without its art; it came on screen without its art. */
void bs_textures_stats_card(bs_textures_stats *st, bool came_on, bool bare, bool came_on_bare);

/* The playback screen went at `frame`: the next RETURN frames are "after
 * playback". storage_ms: storage made before the first frame back, -1 = none. */
void bs_textures_stats_returned(bs_textures_stats *st, uint64_t frame, double storage_ms);
/* After a frame's texture work (bs_textures_begin_frame). */
void bs_textures_stats_begin_frame(bs_textures_stats *st, uint64_t frame);

/* The exit lines. */
typedef struct bs_textures_stats_log {
    bool directed;                         /* direction-aware prefetch was on at the end */
    int cap_mb;                            /* the resident cap */
    double gpu_ms_per_mib, cpu_ms_per_mib; /* the loop uploader's estimates */
} bs_textures_stats_log;
void bs_textures_stats_log_exit(bs_textures_stats *st, const bs_textures_stats_log *ctx);

/* For --bench: see bs_textures_read_counts and bs_textures_card_latencies. */
void bs_textures_stats_read_counts(bs_textures_stats *st, bs_textures_counts *out);
size_t bs_textures_stats_card_latencies(const bs_textures_stats *st, size_t from, size_t to, double *out, size_t max);

#endif
