/* What the texture cache measures about itself; see textures_stats.h. */
#include "ui/textures_stats.h"

#include <stdio.h>
#include <stdlib.h>

#include "core/log.h"
#include "core/util.h"

#define LAT_MAX 8192       /* art-ready samples kept for the log */
#define CARD_LAT_MAX 16384 /* card art-ready samples kept for --bench */
#define SAMPLES_MAX 4096   /* a step's samples kept for its percentile */
#define MIB (1024.0 * 1024.0)
/* Ticket 41: */
#define RETURN_FRAMES 60   /* frames after the playback screen goes that are watched (and logged) */
#define SLOW_MAKE_MS 4.0   /* new storage this slow is logged with what it was for */
#define SLOW_MAKE_LINES 20 /* at most, outside the frames after playback */

static const char *const step_names[BS_TSTEP_COUNT] = {"handoff", "retire",          "new storage", "pooled", "first chunk",
                                                       "chunk",   "memcpy", "glTexSubImage2D", "free"};
static const char *const frame_names[BS_TFRAME_COUNT] = {"animating", "idle", "between frames"};

typedef struct step_stat {
    size_t n;
    double total, max;
    double *v; /* the first SAMPLES_MAX */
} step_stat;

struct bs_textures_stats {
    size_t counts[BS_TSTAT_COUNT];
    /* For the log: ms from art on screen to it being ready. */
    double *lat;
    size_t lat_n;
    /* For --bench (bs_textures_read_counts). */
    double *card_lat;
    size_t card_lat_n;
    size_t cards_shown, cards_bare, card_frames_bare;
    double upload_max[2]; /* animating, any: since the last read */
    step_stat steps[BS_TSTEP_COUNT];
    step_stat frames_by[BS_TFRAME_COUNT]; /* the whole of a frame's texture work */
    size_t over_by[BS_TFRAME_COUNT];      /* frames over their budget by more than 0.5 ms */
    size_t over_make[BS_TFRAME_COUNT];    /* of them, frames that made new storage */
    double over_max[BS_TFRAME_COUNT];
    size_t makes_at_frame;                /* makes at the last bs_textures_stats_frame */
    size_t resident_peak, decoded_peak;
    size_t makes, slow_makes[2]; /* new storage; of it over 1 ms, over 4 ms */
    double makes_ms_total, makes_ms_max;
    /* Uploads on the upload thread (timed a batch at a time) and on the
     * loop thread (timed each), counted apart. */
    size_t thread_uploads, batches;
    double batch_ms_total, batch_ms_max;
    size_t loop_frames;
    double loop_ms_total, loop_ms_max; /* CPU a frame */
    /* Ticket 41: the frames after playback. */
    uint64_t return_until; /* frame number: frames before it are "after playback" */
    size_t returns, return_frames, return_makes; /* cumulative */
    size_t slow_lines;
    double return_make_max_ms, return_frame_max_ms, return_storage_max_ms; /* since the last read */
    double return_make_worst_ms, return_frame_worst_ms;                   /* the whole run, for the log */
};

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void stat_add(step_stat *s, double ms)
{
    if (!s->v)
        s->v = bs_xcalloc(SAMPLES_MAX, sizeof *s->v);
    if (s->n < SAMPLES_MAX)
        s->v[s->n] = ms;
    s->n++;
    s->total += ms;
    if (ms > s->max)
        s->max = ms;
}

/* Its p99, and frees the samples. */
static double stat_p99(step_stat *s)
{
    size_t n = s->n < SAMPLES_MAX ? s->n : SAMPLES_MAX;
    double p = 0;
    if (n) {
        qsort(s->v, n, sizeof *s->v, cmp_double);
        p = s->v[n * 99 / 100];
    }
    free(s->v);
    s->v = NULL;
    return p;
}

bs_textures_stats *bs_textures_stats_create(void)
{
    bs_textures_stats *st = bs_xcalloc(1, sizeof *st);
    st->lat = bs_xcalloc(LAT_MAX, sizeof *st->lat);
    st->card_lat = bs_xcalloc(CARD_LAT_MAX, sizeof *st->card_lat);
    st->return_storage_max_ms = -1;
    return st;
}

void bs_textures_stats_destroy(bs_textures_stats *st)
{
    if (!st)
        return;
    free(st->lat);
    free(st->card_lat);
    for (int k = 0; k < BS_TSTEP_COUNT; k++)
        free(st->steps[k].v);
    for (int k = 0; k < BS_TFRAME_COUNT; k++)
        free(st->frames_by[k].v);
    free(st);
}

void bs_textures_stats_count(bs_textures_stats *st, bs_tstat what, size_t n) { st->counts[what] += n; }

void bs_textures_stats_bytes(bs_textures_stats *st, size_t resident_bytes, size_t decoded_bytes)
{
    if (resident_bytes > st->resident_peak)
        st->resident_peak = resident_bytes;
    if (decoded_bytes > st->decoded_peak)
        st->decoded_peak = decoded_bytes;
}

void bs_textures_stats_step(bs_textures_stats *st, bs_tstep kind, double ms) { stat_add(&st->steps[kind], ms); }

void bs_textures_stats_made(bs_textures_stats *st, double ms)
{
    st->makes++;
    st->makes_ms_total += ms;
    if (ms > st->makes_ms_max)
        st->makes_ms_max = ms;
    st->slow_makes[0] += ms > 1.0;
    st->slow_makes[1] += ms > 4.0;
}

void bs_textures_stats_made_for(bs_textures_stats *st, const bs_textures_made *m)
{
    bool after = m->frame < st->return_until;
    if (after) {
        st->return_makes++;
        if (m->ms > st->return_make_max_ms)
            st->return_make_max_ms = m->ms;
        if (m->ms > st->return_make_worst_ms)
            st->return_make_worst_ms = m->ms;
    }
    if (!after && (m->ms < SLOW_MAKE_MS || st->slow_lines >= SLOW_MAKE_LINES))
        return;
    st->slow_lines += !after;
    char ago[64] = "";
    if (m->was_resident)
        snprintf(ago, sizeof ago, " %llu frames ago", (unsigned long long)m->gone_frames);
    char when[64] = "";
    if (after)
        snprintf(when, sizeof when, ", frame %llu after playback",
                 (unsigned long long)(m->frame + RETURN_FRAMES - st->return_until));
    BS_LOG_I("ui", "art: new storage %.2f ms for a %s, %dx%d%s%s; it was %s%s", m->ms, m->what, m->w, m->h,
             m->mips ? " with mips" : "", when, m->why_gone, ago);
}

void bs_textures_stats_frame(bs_textures_stats *st, bs_tframe kind, double took_ms, double budget_ms, uint64_t frame)
{
    stat_add(&st->frames_by[kind], took_ms);
    if (kind == BS_TFRAME_ANIMATING && took_ms > st->upload_max[0])
        st->upload_max[0] = took_ms;
    if (took_ms > st->upload_max[1])
        st->upload_max[1] = took_ms;
    if (frame < st->return_until) { /* ticket 41: the frames after playback */
        if (took_ms > st->return_frame_max_ms)
            st->return_frame_max_ms = took_ms;
        if (took_ms > st->return_frame_worst_ms)
            st->return_frame_worst_ms = took_ms;
    }
    if (took_ms > budget_ms + 0.5) {
        st->over_by[kind]++;
        st->over_make[kind] += st->makes != st->makes_at_frame;
        if (took_ms - budget_ms > st->over_max[kind])
            st->over_max[kind] = took_ms - budget_ms;
    }
    st->makes_at_frame = st->makes;
}

void bs_textures_stats_loop_frame(bs_textures_stats *st, double took_ms)
{
    st->loop_frames++;
    st->loop_ms_total += took_ms;
    if (took_ms > st->loop_ms_max)
        st->loop_ms_max = took_ms;
}

void bs_textures_stats_batch(bs_textures_stats *st, size_t n, double ms)
{
    st->thread_uploads += n;
    st->batches++;
    st->batch_ms_total += ms;
    if (ms > st->batch_ms_max)
        st->batch_ms_max = ms;
}

void bs_textures_stats_ready(bs_textures_stats *st, bool waited, double ms, bool card)
{
    if (waited && st->lat_n < LAT_MAX)
        st->lat[st->lat_n++] = ms;
    if (waited && card && st->card_lat_n < CARD_LAT_MAX)
        st->card_lat[st->card_lat_n++] = ms;
}

void bs_textures_stats_card(bs_textures_stats *st, bool came_on, bool bare, bool came_on_bare)
{
    st->cards_shown += came_on;
    st->card_frames_bare += bare;
    st->cards_bare += came_on_bare;
}

void bs_textures_stats_returned(bs_textures_stats *st, uint64_t frame, double storage_ms)
{
    st->returns++;
    st->return_until = frame + RETURN_FRAMES;
    if (storage_ms > st->return_storage_max_ms)
        st->return_storage_max_ms = storage_ms;
}

void bs_textures_stats_begin_frame(bs_textures_stats *st, uint64_t frame) { st->return_frames += frame < st->return_until; }

void bs_textures_stats_log_exit(bs_textures_stats *st, const bs_textures_stats_log *ctx)
{
    size_t loop_uploads = st->counts[BS_TSTAT_LOOP_UPLOADS];
    if (st->thread_uploads || loop_uploads)
        BS_LOG_I("ui", "art textures: %zu uploads (with mipmaps), %zu on the upload thread and %zu on the loop thread",
                 st->thread_uploads + loop_uploads, st->thread_uploads, loop_uploads);
    if (st->batches)
        BS_LOG_I("ui",
                 "art textures, upload thread: %zu batches, each waited out on the GPU: %.2f ms mean, %.2f ms max a "
                 "batch",
                 st->batches, st->batch_ms_total / st->batches, st->batch_ms_max);
    if (st->loop_frames)
        BS_LOG_I("ui",
                 "art textures, loop thread: %zu frames uploading, CPU %.2f ms mean, %.2f ms max a frame; "
                 "GPU about %.2f ms a MB (GL timestamps)",
                 st->loop_frames, st->loop_ms_total / st->loop_frames, st->loop_ms_max, ctx->gpu_ms_per_mib);
    if (st->loop_frames) {
        char line[1024];
        size_t len = 0;
        for (int k = 0; k < BS_TSTEP_COUNT && len < sizeof line; k++)
            if (st->steps[k].n)
                len += (size_t)snprintf(line + len, sizeof line - len, "%s%s %.3f/%.2f/%.2f (%zu)", len ? ", " : "",
                                        step_names[k], st->steps[k].total / st->steps[k].n,
                                        stat_p99(&st->steps[k]), st->steps[k].max, st->steps[k].n);
        BS_LOG_I("ui", "art upload steps on the loop, ms mean/p99/max (count): %s; chunks up to fitted to the budget",
                 line);
        len = 0;
        for (int k = 0; k < BS_TFRAME_COUNT && len < sizeof line; k++)
            if (st->frames_by[k].n)
                len += (size_t)snprintf(line + len, sizeof line - len,
                                        "%s%s %.2f mean, %.2f p99, %.2f max, %zu of %zu over by 0.5+ (%zu with new "
                                        "storage, worst +%.2f)",
                                        len ? "; " : "", frame_names[k], st->frames_by[k].total / st->frames_by[k].n,
                                        stat_p99(&st->frames_by[k]), st->frames_by[k].max, st->over_by[k],
                                        st->frames_by[k].n, st->over_make[k], st->over_max[k]);
        BS_LOG_I("ui", "art upload per frame on the loop (all its texture work, CPU ms): %s; GPU about %.2f, "
                       "CPU about %.2f ms a MB of chunks",
                 line, ctx->gpu_ms_per_mib, ctx->cpu_ms_per_mib);
    }
    if (st->makes)
        BS_LOG_I("ui", "art textures: new storage %zu times, %.2f ms mean, %.2f ms max, over 1 ms %zu times, over 4 ms %zu",
                 st->makes, st->makes_ms_total / st->makes, st->makes_ms_max, st->slow_makes[0], st->slow_makes[1]);
    if (st->lat_n) {
        qsort(st->lat, st->lat_n, sizeof *st->lat, cmp_double);
        double sum = 0;
        for (size_t i = 0; i < st->lat_n; i++)
            sum += st->lat[i];
        BS_LOG_I("ui",
                 "art on screen ready after %.1f ms mean, p50 %.1f, p95 %.1f, max %.1f (%zu textures); "
                 "resident peak %.1f MB, decoded waiting peak %.1f MB, %zu decoded dropped unwanted",
                 sum / st->lat_n, st->lat[st->lat_n / 2], st->lat[st->lat_n * 95 / 100], st->lat[st->lat_n - 1],
                 st->lat_n, st->resident_peak / MIB, st->decoded_peak / MIB, st->counts[BS_TSTAT_DROPPED]);
    }
    size_t cancelled = st->counts[BS_TSTAT_CANCELLED], dropped_soon = st->counts[BS_TSTAT_DROPPED_SOON],
           soon_held = st->counts[BS_TSTAT_SOON_HELD];
    if (ctx->directed || cancelled || dropped_soon || soon_held)
        BS_LOG_I("ui", "art prefetch (direction-aware): %zu loads cancelled out of the window, %zu decoded dropped "
                       "out of it, %zu frames a prefetch waited for room in the caps, %zu prefetched evicted to stay under the "
                       "cap",
                 cancelled, dropped_soon, soon_held, st->counts[BS_TSTAT_EVICTED_SOON]);
    size_t missing = st->counts[BS_TSTAT_MISSING], bad_files = st->counts[BS_TSTAT_BAD_FILES];
    if (st->thread_uploads || loop_uploads || missing || bad_files)
        BS_LOG_I("ui",
                 "art textures: %zu evicted off screen over the %d MB cap (loaded again when wanted), "
                 "%zu loads found no file yet (placeholder until the art is made), %zu a file that won't read or "
                 "decode; no upload is skipped or lost",
                 st->counts[BS_TSTAT_EVICTED], ctx->cap_mb, missing, bad_files);
    if (st->returns)
        BS_LOG_I("ui", "art after playback: %zu returns; in their first %d frames %zu new storage (worst %.2f ms), the "
                       "worst frame's texture work %.2f ms",
                 st->returns, RETURN_FRAMES, st->return_makes, st->return_make_worst_ms, st->return_frame_worst_ms);
}

void bs_textures_stats_read_counts(bs_textures_stats *st, bs_textures_counts *out)
{
    out->cards_shown = st->cards_shown;
    out->cards_bare = st->cards_bare;
    out->card_frames_bare = st->card_frames_bare;
    out->cards_ready = st->card_lat_n;
    out->upload_max_ms = st->upload_max[0];
    out->upload_max_any_ms = st->upload_max[1];
    st->upload_max[0] = st->upload_max[1] = 0;
    out->returns = st->returns;
    out->return_frames = st->return_frames;
    out->return_makes = st->return_makes;
    out->return_make_max_ms = st->return_make_max_ms;
    out->return_frame_max_ms = st->return_frame_max_ms;
    out->return_storage_ms = st->return_storage_max_ms;
    st->return_make_max_ms = st->return_frame_max_ms = 0;
    st->return_storage_max_ms = -1;
}

size_t bs_textures_stats_card_latencies(const bs_textures_stats *st, size_t from, size_t to, double *out, size_t max)
{
    size_t n = 0;
    for (size_t i = from; i < to && i < st->card_lat_n && n < max; i++)
        out[n++] = st->card_lat[i];
    return n;
}
