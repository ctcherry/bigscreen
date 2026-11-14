/* The renderer's texture cache; see textures.h. */
#include "ui/textures.h"

#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/art_codec.h"
#include "platform/art_io.h"
#include "platform/art_store.h"
#include "ui/gfx.h"
#include "ui/mono.h"
#include "ui/prefetch_rules.h"
#include "ui/renderer.h"
#include "ui/texture_rules.h"
#include "ui/ui.h"
#include "ui/upload_context_os.h"

#define BUCKETS 8192
#define LOADERS 2
#define MAX_QUEUED 6 /* loads handed to the loaders at once */
#define POOL 16      /* dropped textures kept for reuse by the next of the same size and levels */
/* ... and their bytes, at most, at 1080p; 4x that at 4K. Outside the
 * resident cap (UR-16): 16 backdrops would be 133 MB over it at 1080p. */
#define POOL_CAP_1080P (24u << 20)
#define POOL_CAP_MAX_FACTOR 4.0
#define STALE_FRAMES 30 /* decoded art nobody asked for in this many frames is dropped before its upload */
/* Decoded art waiting for upload, at most (bytes) at 1080p; 4x that at 4K,
 * where the art isn't fitted smaller. */
#define DECODED_CAP_1080P (48u << 20)
#define DECODED_CAP_MAX_FACTOR 4.0
#define RESIDENT_CAP_MAX_FACTOR 2.0 /* BS_TEXTURES_MAX_MB at 1080p, twice that at 4K */
#define UP_RING_BYTES (32u << 20) /* the upload thread's staging buffer */
#define LAT_MAX 8192 /* art-ready samples kept for the log */
#define CARD_LAT_MAX 16384 /* card art-ready samples kept for --bench */
#define HURRY_EVERY_MS 1000.0 /* a missing texture on screen asks the Artwork Pipeline again after this */
/* Uploads on the loop thread (no upload thread): */
#define CHUNK_BYTES (256 * 1024) /* rows of one mip level staged and uploaded at a time */
#define RING_BYTES (16u << 20)   /* the staging pixel buffer, reused as frames' fences signal */
#define RING_ALIGN 256
#define FRAMES 8                 /* frames whose uploads may be on the GPU at once */
#define MIB (1024.0 * 1024.0)
#define GPU_MS_PER_MIB_PRIOR 0.5 /* until GL timestamps have measured it */
#define CPU_MS_PER_MIB_PRIOR 0.5 /* a chunk's staging and copy call, until measured */
#define MAKE_MS_PRIOR 0.5        /* new storage, until measured */
#define MAKE_RECENT 8            /* new storage times whose median decides a later step's */
#define FIRST_MS_PRIOR 0.1       /* a first chunk's extra, until measured */
/* BIGSCREEN_EXP_UPLOAD_CAP (on by default): every single step fits the
 * budget, not only the frame's sum. */
#define CHUNK_MIN_BYTES (32 * 1024)
#define CHUNK_TARGET_MS 0.5 /* a chunk's CPU plus GPU time, at most (or a quarter of the budget) */
#define RETIRE_MAX 2        /* upload frames retired a call */
#define STARVE_FRAMES 8     /* costly new storage waits at most this many frames */
/* Ticket 39: */
#define RETURN_FRAMES 60    /* frames after the playback screen goes that are watched (and logged) */
#define SLOW_MAKE_MS 4.0    /* new storage this slow is logged with what it was for */
#define SLOW_MAKE_LINES 20  /* at most, outside the frames after playback */
/* BIGSCREEN_EXP_PREFETCH (ticket 31): */
#define RECENT_FRAMES 60    /* a prefetch never makes room by evicting art wanted this recently */
#define SOON_SLOTS (MAX_QUEUED - 1) /* prefetches leave a loader slot for visible art */
#define AVG_BYTES_PRIOR (512u << 10) /* a texture's bytes, until some are resident */
#define ROOM_BATCH 8        /* textures' worth of old art evicted at a time to make room for prefetches */
#define ROOM_RETRY_FRAMES 15 /* after finding nothing old to evict, frames before looking again */
/* BIGSCREEN_EXP_PREFETCH unset: direction-aware up to about 1080p's
 * pixels, a fixed margin above (bs_prefetch_directed). Measured (ticket
 * 31): at 1080p it halves the cards drawn without art in a fast scroll;
 * at 4K, where uploads can't keep up and the resident cap holds fewer
 * rows, it lengthened some waits. */

/* For the exit log: what a single step on the loop thread can cost. */
typedef enum step_kind {
    S_HANDOFF, /* finished loads taken, and decoded art pruned */
    S_RETIRE,  /* fences checked, textures made ready */
    S_MAKE,    /* a texture with new storage */
    S_REUSE,   /* a texture from the pool */
    S_FIRST,   /* the first chunk into a texture (where a driver may allocate lazily) */
    S_CHUNK,   /* any later chunk */
    S_COPY,    /* of a chunk: the copy into the staging buffer */
    S_SUB,     /* of a chunk: glTexSubImage2D */
    S_FREE,    /* uploaded art's pixels freed */
    S_KINDS
} step_kind;

static const char *const step_names[S_KINDS] = {"handoff", "retire", "new storage", "pooled", "first chunk",
                                                "chunk", "memcpy", "glTexSubImage2D", "free"};

#define SAMPLES_MAX 4096 /* kept for the percentiles */

typedef struct step_stat {
    size_t n;
    double total, max;
    double *v; /* the first SAMPLES_MAX */
} step_stat;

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

static int cmp_double(const void *a, const void *b);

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

/* Frames with upload work, by the budget they had. */
enum { F_ANIM, F_IDLE, F_PUMP, F_KINDS };
static const char *const frame_names[F_KINDS] = {"animating", "idle", "between frames"};

typedef enum entry_state {
    E_WANTED,  /* not loaded; load when asked for */
    E_QUEUED,  /* with a loader */
    E_DECODED, /* pixels waiting for upload */
    E_UPLOADING, /* loop thread: its storage made, chunks going up; drawn once its fence signals */
    E_READY,   /* on the GPU */
    E_MISSING, /* no file (yet), or a bad one (`bad`); waits for art_ready */
} entry_state;

typedef struct entry {
    char *handle;
    bs_art_variant variant;
    bs_fit_kind fit; /* with handle and variant, the key: Search's posters apart from the grids' (UR-15) */
    entry_state state;
    bs_texture tex;
    bs_image pixels;        /* E_DECODED; for the loop thread with its mip levels after (levels) */
    int levels;             /* mip levels in pixels: 0 = level 0 only (the GPU makes the rest) */
    int up_level, up_row;   /* E_UPLOADING: the next chunk */
    uint64_t last_wanted;   /* frame number */
    uint64_t drawn;         /* frame number + 1 a painter last asked for it to draw; 0 = never */
    uint64_t listed;        /* frame number + 1 it went on a want list; 0 = never */
    bool recheck;           /* art_ready came while queued: a miss isn't final */
    bool bad;               /* its last load found a file that won't read or decode: logged once, never hurried */
    double hurried_ms;      /* monotonic ms it last asked the pipeline to hurry; 0 = never */
    struct entry *next;     /* bucket chain */
    struct entry *job_next; /* loader queue / results */
    int stored_w, stored_h; /* the file's size, before any fit */
    bool mips;              /* its texture has a mip chain */
    bool reduced;           /* decoded smaller than the file (fitted to the framebuffer) */
    size_t bytes;           /* pixels held while decoded; the texture's bytes while resident */
    double asked_ms;        /* a painter first asked for it to draw and it wasn't ready; 0 = not waiting */
    bool card;              /* asked_ms is a card's (bs_textures_get_card) */
    bool borrowed;          /* a Search poster drawn with the grids' copy meanwhile: no fade-in once its own is up */
    bool soon;              /* E_QUEUED as a prefetch (BIGSCREEN_EXP_PREFETCH) */
    uint64_t queued_at;     /* frame number + 1 its load started */
    uint64_t near_at;       /* frame number + 1 it was last asked for as near (BIGSCREEN_EXP_PREFETCH_TIERS) */
    unsigned char tier;     /* bs_prefetch_tier of this frame's asks (last_wanted's): the nearest */
    bool deep;              /* queued as a deep prefetch (under the lock) */
    unsigned rank;          /* the order it was asked for in its frame (last_wanted's) */
    int io_slot;            /* its last load's art_io record (ticket 37), -1 = none */
    bool pinned;            /* shown by the screen the playback screen covers: kept (ticket 41) */
    unsigned char gone;     /* why it last left the GPU or its decoded pixels went (gone_kind) */
    uint64_t gone_frame;    /* the frame that happened in */
} entry;

/* Why art isn't resident now that it was or nearly was (ticket 41's log). */
typedef enum gone_kind { G_NEVER, G_CAP, G_ROOM, G_FB, G_STALE, G_KINDS } gone_kind;
static const char *const gone_names[G_KINDS] = {
    "never on the GPU before", "evicted over the resident cap", "evicted to make room for a prefetch",
    "dropped for a bigger framebuffer", "decoded, then dropped unwanted before its upload"};
static const char *const variant_names[BS_ART_VARIANT_COUNT] = {"card", "backdrop", "logo", "landscape card"};

struct bs_textures {
    char *art_dir;
    bs_art_store *store;  /* the art is read through it (ticket 37b) */
    bool own_store;       /* opened here (none given) */
    bs_artwork *artwork; /* to hurry art on screen that isn't made yet; may be NULL */
    entry *buckets[BUCKETS];
    uint64_t frame;
    size_t resident, resident_bytes;
    bool fit;   /* art decoded at the size it is drawn (BIGSCREEN_ART_FIT=0: full size) */
    bool pump;  /* uploads between frames (BIGSCREEN_UPLOAD_PUMP=0: a frame each step) */
    int fb_w, fb_h;           /* the framebuffer art is fitted to (loop) */
    int load_fb_w, load_fb_h; /* the same, for the loaders (under the lock) */
    double now_ms;            /* this frame's */
    size_t decoded_bytes;     /* pixels waiting for their upload (E_DECODED, and cur) */
    size_t ready_shown;       /* became ready while on screen, since the last frame or pump */
    /* For the log: ms from a card coming on screen to its art being
     * ready, the peaks, decoded art dropped unwanted, and new storage. */
    double *lat;
    size_t lat_n;
    /* For --bench (bs_textures_read_counts). */
    double *card_lat;
    size_t card_lat_n;
    size_t cards_shown, cards_bare, card_frames_bare;
    double upload_max[2]; /* animating, any: since the last read */
    step_stat steps[S_KINDS];
    step_stat frames_by[F_KINDS]; /* the whole of a frame's texture work */
    size_t over_by[F_KINDS];      /* frames over their budget by more than 0.5 ms */
    size_t over_make[F_KINDS];    /* of them, frames that made new storage */
    double over_max[F_KINDS];
    bool cap;                     /* BIGSCREEN_EXP_UPLOAD_CAP */
    bool storage_later;           /* BIGSCREEN_EXP_STORAGE_LATER: new storage after a frame's first step, if it fits */
    bool directed;                /* direction-aware prefetch, now */
    int prefetch_env;             /* BIGSCREEN_EXP_PREFETCH: 1 on, 0 off, -1 unset (by framebuffer) */
    bool tiers;                   /* BIGSCREEN_EXP_PREFETCH_TIERS (directed only): near art ahead of deep */
    bool deep;                    /* BIGSCREEN_EXP_PREFETCH_DEEP=0 (with tiers): in view and near only */
    uint64_t recent_frames;       /* RECENT_FRAMES, or BIGSCREEN_EXP_PREFETCH_KEEP_MS at 60 Hz */
    bool pool_rotate;             /* BIGSCREEN_EXP_POOL_ROTATE: a full pool drops its oldest, not the newcomer */
    int deep_busy;                /* loaders decoding a deep prefetch (under the lock) */
    size_t preempted, near_room;  /* for the log: deep loads taken back for nearer ones; near uploads that made room */
    size_t parked;                /* for the log: deep uploads parked part way for art on screen */
    unsigned asks;                /* asked for so far this frame (an entry's rank) */
    size_t cancelled, dropped_soon; /* for the log: prefetch loads cancelled, decoded prefetches dropped */
    size_t soon_held;             /* frames a prefetch waited for room in the caps */
    size_t evicted_soon;          /* prefetched art evicted in the window to stay under the cap */
    uint64_t room_next;           /* the frame make_room may look again */
    unsigned shown_waiting;       /* drawn this frame without its art (a file to load): prefetches wait */
    double cpu_ms_per_mib;        /* a chunk's CPU time, measured */
    double make_ms;               /* new storage, measured */
    double make_recent[MAKE_RECENT]; /* the last new storage times, for the later-step estimate */
    size_t make_recent_n;
    double first_ms;              /* a texture's first chunk beyond the others, measured */
    uint64_t made_frame;          /* frame number + 1 new storage was last made */
    bs_ptr_list trash;            /* pixels for the loaders to free (under the lock) */
    size_t resident_peak, decoded_peak, dropped;
    size_t makes, slow_makes[2]; /* new storage; of it over 1 ms, over 4 ms */
    double makes_ms_total, makes_ms_max;
    /* Asked for this frame and not loaded: visible first, then nearby. */
    bs_ptr_list want_now, want_soon, want_near;
    int queued;     /* E_QUEUED count */
    bs_texture pool[POOL]; /* dropped, storage kept (allocating it is ~0.3-1 ms) */
    int pool_levels[POOL];
    /* With the upload thread: a fence the loop's context set when it pooled
     * the texture, so the upload thread's context doesn't overwrite it
     * while a frame that drew it may still be on the GPU. */
    GLsync pool_fence[POOL];
    int pool_count;
    /* For the log. Evicted textures were off screen and go back to
     * E_WANTED, so they load again if asked for; missing = loads that
     * found no file (the card keeps its placeholder until art_ready). */
    size_t evictions, missing, bad_files; /* bad_files: loads that found a file that won't read or decode */
    /* Uploads on the upload thread (timed a batch at a time) and on the
     * loop thread (timed each), counted apart. */
    size_t thread_uploads, batches;
    double batch_ms_total, batch_ms_max;
    size_t loop_uploads, loop_frames;
    double loop_ms_total, loop_ms_max; /* CPU a frame */
    /* Shared with the loaders. */
    pthread_mutex_t lock;
    pthread_cond_t work;
    entry *jobs, *jobs_tail, *results; /* singly linked */
    bool stop;
    pthread_t threads[LOADERS];
    int thread_count;
    bool results_waiting; /* mirror of results != NULL, read without the lock by the loop */
    /* The upload thread, with a GL context sharing the loop's: decoded art
     * goes from the loaders to it (upq) and on to `results` once it is on
     * the GPU, so the loop thread never pays for an upload (ticket 27:
     * iris spends 1.5-5 ms creating a texture's storage and 3-10 ms
     * allocating a 1080p pixel buffer). Without the shared context, the
     * loop uploads under the frame budget as before. */
    bool gl_thread;
    pthread_t up_thread;
    pthread_cond_t up_work;
    entry *upq;
    bs_upload_context *up_ctx; /* its context (upload_context_os.h) */
    int up_started; /* 0 starting, 1 its context is current, -1 it isn't */
    bool up_storage; /* immutable texture storage, in its context */
    /* Its staging buffer, made once (no buffer a texture, ticket 27: 3-10
     * ms each for a 1080p backdrop on iris); all of it is free again after
     * each batch's wait. */
    bool up_ring_tried;
    GLuint up_ring;
    uint8_t *up_map; /* mapped for good (GL_ARB_buffer_storage), else NULL: glBufferSubData */
    size_t up_head;
    /* Without it (Windows' default, ticket 24: a second context costs a
     * driver thread for good on NVIDIA), the loop uploads. The loaders make
     * the mip levels, and each frame the loop stages a few chunks of rows
     * in a pixel buffer ring and copies them into the texture from there
     * (glTexSubImage2D from a buffer: a DMA on the GPU), until the frame's
     * upload budget of CPU time plus estimated GPU time is spent, so one
     * poster may take a few frames. On-screen art goes first. A texture is
     * drawn only once the fence after its last chunk has signalled. */
    bs_ptr_list waiting; /* E_DECODED */
    entry *cur;          /* E_UPLOADING with chunks left */
    bool ring_tried;
    GLuint ring;          /* 0 = none (couldn't make it) */
    uint8_t *ring_map;    /* mapped for good (GL_ARB_buffer_storage), else NULL: mapped per chunk */
    size_t ring_head, ring_used;
    bool storage;         /* immutable texture storage */
    bool warmed;          /* warm_up_storage has run */
    struct up_frame {
        GLsync fence;     /* after the frame's chunks */
        GLuint q[2];      /* GL timestamps around them */
        size_t bytes;     /* pixels uploaded */
        size_t ring_bytes; /* ring space used, padding included */
        entry *done;      /* textures whose last chunk went in this frame */
    } frames[FRAMES];
    int frame_first, frame_count;
    double gpu_ms_per_mib; /* the uploads' GPU time, measured */
    /* Ticket 39, across playback: the art the covered screen showed stays
     * (BIGSCREEN_EXP_PIN_COVERED), storage for the return is made before
     * the page's first frame (BIGSCREEN_EXP_RETURN_STORAGE), and the first
     * frames back are watched. */
    bool pin_covered, return_storage;
    bool covered;
    double covered_ms;           /* monotonic ms the playback screen came up */
    bs_ptr_list pinned;
    uint64_t return_until;       /* frame number: frames before it are "after playback" */
    size_t returns, return_frames, return_makes; /* for the log and --bench (cumulative) */
    size_t slow_lines;
    double return_make_max_ms, return_frame_max_ms, return_storage_max_ms; /* since the last read */
    double return_make_worst_ms, return_frame_worst_ms; /* the whole run, for the log */
    /* Ticket 57: storage for the first poster and landscape card, made
     * after the first frame (BIGSCREEN_EXP_FIRST_STORAGE), and whether
     * each kind's first upload has been logged. */
    bool first_storage, first_made;
    GLuint first_ids[2]; /* pooled until an upload takes them */
    bool first_logged[2];
};

/* What a variant is decoded for when its painter doesn't say: a card file
 * as the grids' and Home's cards (Search's results ask for
 * BS_FIT_SEARCH_CARD through the _fit calls). */
static bs_fit_kind fit_kind(bs_art_variant v)
{
    return v == BS_ART_BACKDROP ? BS_FIT_BACKDROP : v == BS_ART_LOGO ? BS_FIT_LOGO : BS_FIT_CARD;
}

static unsigned hash(const char *handle, bs_art_variant v, bs_fit_kind fit)
{
    unsigned h = 2166136261u ^ (unsigned)v ^ ((unsigned)fit << 8);
    for (const unsigned char *p = (const unsigned char *)handle; *p; p++)
        h = (h ^ *p) * 16777619u;
    return h % BUCKETS;
}

static entry *find(bs_textures *tc, const char *handle, bs_art_variant v, bs_fit_kind fit, bool create)
{
    entry **b = &tc->buckets[hash(handle, v, fit)];
    for (entry *e = *b; e; e = e->next)
        if (e->variant == v && e->fit == fit && strcmp(e->handle, handle) == 0)
            return e;
    if (!create)
        return NULL;
    entry *e = bs_xcalloc(1, sizeof *e);
    e->handle = bs_xstrdup(handle);
    e->variant = v;
    e->fit = fit;
    e->state = E_WANTED;
    e->io_slot = -1;
    e->next = *b;
    *b = e;
    return e;
}

/* ---- Loaders ------------------------------------------------------------------ */

/* RGB -> RGBA (opaque), on the loader, so the upload is a plain copy. */
static void expand_rgba(bs_image *img)
{
    bs_image out = bs_image_new(img->w, img->h, 4);
    size_t n = (size_t)img->w * img->h;
    for (size_t i = 0; i < n; i++) {
        memcpy(out.px + i * 4, img->px + i * 3, 3);
        out.px[i * 4 + 3] = 255;
    }
    bs_image_free(img);
    *img = out;
}

/* What the art_io timing (ticket 37) files a load under. The poster's
 * blurred backdrop is the backdrop variant at the fallback's size. */
static bs_art_io_kind io_kind(bs_art_variant v, int stored_w, int stored_h)
{
    switch (v) {
    case BS_ART_CARD: return BS_ART_IO_CARD;
    case BS_ART_LANDSCAPE: return BS_ART_IO_CARD2;
    case BS_ART_LOGO: return BS_ART_IO_LOGO;
    default:
        return stored_w == BS_ART_FALLBACK_W && stored_h == BS_ART_FALLBACK_H ? BS_ART_IO_FALLBACK
                                                                               : BS_ART_IO_BACKDROP;
    }
}

typedef struct fit_ctx {
    bs_fit_kind kind;
    bool on;
    int fb_w, fb_h;
    int w, h; /* the file's size, once read */
} fit_ctx;

static void fit_size(void *ctx, int w, int h, int *min_w, int *min_h)
{
    fit_ctx *f = ctx;
    f->w = w;
    f->h = h;
    if (f->on)
        bs_fit_min_size(f->kind, w, h, f->fb_w, f->fb_h, min_w, min_h);
}

static void *loader_main(void *arg)
{
    bs_textures *tc = arg;
    bs_art_store_reader *reader = bs_art_store_reader_open(tc->store); /* this thread's own */
    pthread_mutex_lock(&tc->lock);
    while (!tc->stop) {
        if (tc->trash.count) {
            /* Uploaded art's pixels, freed here rather than on the loop
             * (a large free unmaps it: tenths of a ms, more on Windows). */
            void *px = tc->trash.items[--tc->trash.count];
            pthread_mutex_unlock(&tc->lock);
            free(px);
            pthread_mutex_lock(&tc->lock);
            continue;
        }
        /* The first job; with tiers, a deep prefetch only while another
         * loader stays free for visible and near art. */
        entry *e = tc->jobs, *prev = NULL;
        while (e && e->deep && !bs_prefetch_deep_may_start(tc->deep_busy, tc->thread_count)) {
            prev = e;
            e = e->job_next;
        }
        if (!e) {
            pthread_cond_wait(&tc->work, &tc->lock);
            continue;
        }
        if (prev)
            prev->job_next = e->job_next;
        else
            tc->jobs = e->job_next;
        if (tc->jobs_tail == e)
            tc->jobs_tail = prev;
        bool deep = e->deep;
        tc->deep_busy += deep;
        char key[BS_ART_KEY_MAX];
        bs_art_key(e->handle, key);
        fit_ctx fit = {.kind = e->fit, .on = tc->fit, .fb_w = tc->load_fb_w, .fb_h = tc->load_fb_h};
        pthread_mutex_unlock(&tc->lock);
        /* Only the loader touches e->pixels while E_QUEUED. JPEGs come
         * straight out as RGBA, at the size they are drawn. */
        char *error = NULL;
        uint64_t ns[BS_ART_IO_STAGES] = {0}; /* ticket 37: each step timed */
        bs_image_want want = {.fit = fit_size, .ctx = &fit, .rgba = true, .ns = ns};
        unsigned char *bytes = NULL;
        size_t len = 0;
        /* The store's lookup and read are timed as open and read (ticket 37b). */
        int got = bs_art_store_get(tc->store, reader, key, e->variant, &bytes, &len, ns);
        bool loaded = got == 0 && bs_image_decode_as(bytes, len, &want, &e->pixels, &error);
        free(bytes);
        /* No file is art not made yet (the pipeline is hurried for it); a
         * file that won't read or decode is logged, once an entry (UR-13). */
        bool bad = !loaded && got != ENOENT;
        if (bad && !e->bad)
            BS_LOG_W("ui", "art: the %s of %s is on file but won't %s (%s); its placeholder stays",
                     variant_names[e->variant], e->handle, got ? "read" : "decode",
                     got ? strerror(got) : error ? error : "failed");
        e->bad = bad;
        if (!loaded) {
            e->pixels = (bs_image){0};
        } else if (e->pixels.channels == 3) {
            uint64_t t0 = bs_art_io_now();
            expand_rgba(&e->pixels);
            ns[BS_ART_IO_OTHER] += bs_art_io_now() - t0;
        }
        e->levels = 0;
        e->io_slot = -1;
        if (e->pixels.px) {
            e->stored_w = fit.w ? fit.w : e->pixels.w; /* PNG and WebP: never fitted */
            e->stored_h = fit.h ? fit.h : e->pixels.h;
            e->reduced = e->pixels.w < e->stored_w;
            e->mips = bs_fit_needs_mips(fit.kind, e->stored_w);
            /* The loop uploads the mip levels too, rather than
             * glGenerateMipmap in its frame (gl_thread never changes while
             * loaders run); the upload thread has the GPU make them. */
            uint64_t t0 = bs_art_io_now();
            e->levels = !e->mips ? 1 : !tc->gl_thread ? bs_image_add_mips(&e->pixels) : 0;
            ns[BS_ART_IO_OTHER] += bs_art_io_now() - t0;
            e->bytes = bs_image_mip_offset(e->pixels.w, e->pixels.h, e->levels > 0 ? e->levels : 1);
            /* Loaded art only (a missing file is a placeholder, not art). */
            e->io_slot = bs_art_io_begin(io_kind(e->variant, e->stored_w, e->stored_h));
            for (int st = BS_ART_IO_OPEN; st <= BS_ART_IO_OTHER; st++)
                bs_art_io_add(e->io_slot, (bs_art_io_stage)st, ns[st]);
        }
        free(error);
        pthread_mutex_lock(&tc->lock);
        if (deep) {
            tc->deep_busy--;
            pthread_cond_broadcast(&tc->work); /* a deep job may wait for it */
        }
        if (tc->gl_thread && e->pixels.px) {
            e->job_next = tc->upq;
            tc->upq = e;
            pthread_cond_signal(&tc->up_work);
            continue;
        }
        e->job_next = tc->results;
        tc->results = e;
        __atomic_store_n(&tc->results_waiting, true, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&tc->lock);
        bs_ui_wake();
        pthread_mutex_lock(&tc->lock);
    }
    pthread_mutex_unlock(&tc->lock);
    bs_art_store_reader_close(reader);
    return NULL;
}

static bool start_upload_thread(bs_textures *tc);

/* An on/off setting from the environment: "0" is off. */
static bool env_on(const char *name)
{
    const char *v = getenv(name);
    return !(v && strcmp(v, "0") == 0);
}

/* The same, off by default ("1" is on). */
static bool env_set(const char *name)
{
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

bs_textures *bs_textures_create(const char *art_dir, bs_art_store *store)
{
    bs_textures *tc = bs_xcalloc(1, sizeof *tc);
    tc->fit = env_on("BIGSCREEN_ART_FIT");
    tc->pump = env_on("BIGSCREEN_UPLOAD_PUMP");
    tc->cap = env_on("BIGSCREEN_EXP_UPLOAD_CAP");
    tc->storage_later = env_on("BIGSCREEN_EXP_STORAGE_LATER");
    const char *pf = getenv("BIGSCREEN_EXP_PREFETCH");
    tc->prefetch_env = pf && *pf ? env_set("BIGSCREEN_EXP_PREFETCH") : -1;
    tc->pool_rotate = env_on("BIGSCREEN_EXP_POOL_ROTATE"); /* on by default */
    tc->tiers = env_set("BIGSCREEN_EXP_PREFETCH_TIERS");
    tc->deep = !tc->tiers || env_on("BIGSCREEN_EXP_PREFETCH_DEEP");
    const char *keep = getenv("BIGSCREEN_EXP_PREFETCH_KEEP_MS");
    tc->recent_frames = keep && atoi(keep) > 0 ? (uint64_t)atoi(keep) * 60 / 1000 : RECENT_FRAMES;
    if (tc->recent_frames != RECENT_FRAMES)
        BS_LOG_I("ui", "art prefetch evicts only art nobody wanted in the last %d ms (BIGSCREEN_EXP_PREFETCH_KEEP_MS)",
                 atoi(keep));
    if (!tc->pool_rotate)
        BS_LOG_I("ui", "art texture pool keeps its oldest when full (BIGSCREEN_EXP_POOL_ROTATE=0)");
    if (!tc->storage_later)
        BS_LOG_I("ui", "loop uploads make new storage only as a frame's first step (BIGSCREEN_EXP_STORAGE_LATER=0)");
    tc->pin_covered = env_on("BIGSCREEN_EXP_PIN_COVERED");
    tc->return_storage = env_on("BIGSCREEN_EXP_RETURN_STORAGE");
    tc->first_storage = env_on("BIGSCREEN_EXP_FIRST_STORAGE");
    if (!tc->pin_covered || !tc->return_storage)
        BS_LOG_I("ui", "across playback: the covered screen's art %s, storage for the return %s",
                 tc->pin_covered ? "kept" : "evictable (BIGSCREEN_EXP_PIN_COVERED=0)",
                 tc->return_storage ? "made before the first frame" : "made on the frames (BIGSCREEN_EXP_RETURN_STORAGE=0)");
    if (tc->tiers)
        BS_LOG_I("ui", "art prefetch tiers on (BIGSCREEN_EXP_PREFETCH_TIERS)%s",
                 tc->deep ? "" : ", in view and near only (BIGSCREEN_EXP_PREFETCH_DEEP=0)");
    tc->return_storage_max_ms = -1;
    tc->cpu_ms_per_mib = CPU_MS_PER_MIB_PRIOR;
    tc->make_ms = MAKE_MS_PRIOR;
    tc->first_ms = FIRST_MS_PRIOR;
    if (!tc->fit || !tc->pump)
        BS_LOG_I("ui", "art %s, %s", tc->fit ? "fitted to the framebuffer" : "at full size (BIGSCREEN_ART_FIT=0)",
                 tc->pump ? "uploaded between frames" : "uploaded in frames only (BIGSCREEN_UPLOAD_PUMP=0)");
    tc->lat = bs_xcalloc(LAT_MAX, sizeof *tc->lat);
    tc->card_lat = bs_xcalloc(CARD_LAT_MAX, sizeof *tc->card_lat);
    pthread_mutex_init(&tc->lock, NULL);
    pthread_cond_init(&tc->work, NULL);
    pthread_cond_init(&tc->up_work, NULL);
    if (art_dir) {
        tc->art_dir = bs_xstrdup(art_dir);
        tc->store = store;
        if (!tc->store) {
            tc->store = bs_art_store_open(&(bs_art_store_options){.art_dir = art_dir});
            tc->own_store = true;
        }
        if (start_upload_thread(tc))
            BS_LOG_I("ui", "art uploads on their own thread (a shared GL context)");
        else
            BS_LOG_I("ui", "art uploads on the loop thread (one GL context), under the frame's upload budget");
        for (int i = 0; i < LOADERS; i++)
            if (pthread_create(&tc->threads[tc->thread_count], NULL, loader_main, tc) == 0)
                tc->thread_count++;
    }
    return tc;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* It is on the GPU from now: drawn from the next frame. */
static void became_ready(bs_textures *tc, entry *e, double now_ms)
{
    e->state = E_READY;
    e->tex.ready_ms = now_ms;
    if (e->drawn == tc->frame) { /* on screen in the last frame */
        tc->ready_shown++;
        if (e->asked_ms > 0 && tc->lat_n < LAT_MAX)
            tc->lat[tc->lat_n++] = now_ms - e->asked_ms;
        if (e->asked_ms > 0 && e->card && tc->card_lat_n < CARD_LAT_MAX)
            tc->card_lat[tc->card_lat_n++] = now_ms - e->asked_ms;
    }
    e->asked_ms = 0;
    e->card = false;
}

/* New storage made, taking `took` ms (either upload path; one runs). */
static void count_make(bs_textures *tc, double took)
{
    tc->makes++;
    tc->makes_ms_total += took;
    if (took > tc->makes_ms_max)
        tc->makes_ms_max = took;
    tc->slow_makes[0] += took > 1.0;
    tc->slow_makes[1] += took > 4.0;
}

/* New storage made on the loop for e (ticket 41): in the frames after
 * playback, or slow, it is logged with what it was for and why it wasn't
 * resident. */
static void note_make(bs_textures *tc, const entry *e, double took)
{
    bool after = tc->frame < tc->return_until;
    if (after) {
        tc->return_makes++;
        if (took > tc->return_make_max_ms)
            tc->return_make_max_ms = took;
        if (took > tc->return_make_worst_ms)
            tc->return_make_worst_ms = took;
    }
    if (!after && (took < SLOW_MAKE_MS || tc->slow_lines >= SLOW_MAKE_LINES))
        return;
    tc->slow_lines += !after;
    char ago[64] = "";
    if (e->gone != G_NEVER)
        snprintf(ago, sizeof ago, " %llu frames ago", (unsigned long long)(tc->frame - e->gone_frame));
    char when[64] = "";
    if (after)
        snprintf(when, sizeof when, ", frame %llu after playback",
                 (unsigned long long)(tc->frame + RETURN_FRAMES - tc->return_until));
    BS_LOG_I("ui", "art: new storage %.2f ms for a %s, %dx%d%s%s; it was %s%s", took, variant_names[e->variant],
             e->pixels.w, e->pixels.h, e->levels > 1 ? " with mips" : "", when, gone_names[e->gone], ago);
}

static size_t pool_cap(const bs_textures *tc)
{
    return bs_fit_scale_cap(POOL_CAP_1080P, tc->fb_w, tc->fb_h, POOL_CAP_MAX_FACTOR);
}

/* The pool's bytes over its cap with `add` more (under the lock with the
 * upload thread). */
static bool pool_over_with(const bs_textures *tc, size_t add)
{
    size_t bytes = add;
    for (int i = 0; i < tc->pool_count; i++)
        bytes += bs_fit_texture_bytes(tc->pool[i].w, tc->pool[i].h, tc->pool_levels[i] > 1);
    return bytes > pool_cap(tc);
}

/* Into the pool for the next texture of its size and levels (rotating a
 * full one, by count or bytes, else false: the caller deletes it). */
static bool pool_put(bs_textures *tc, bs_texture tex, int levels)
{
    size_t bytes = bs_fit_texture_bytes(tex.w, tex.h, levels > 1);
    if (tc->gl_thread)
        pthread_mutex_lock(&tc->lock);
    bool fits = bytes <= pool_cap(tc); /* in an empty pool: else the pool isn't emptied for it */
    while (tc->pool_rotate && fits && tc->pool_count && (tc->pool_count == POOL || pool_over_with(tc, bytes))) {
        /* Full: the oldest goes (it may be a size nothing asks for now),
         * so the pool keeps the sizes in use. */
        GLuint old = tc->pool[0].id;
        glDeleteTextures(1, &old);
        if (tc->pool_fence[0])
            glDeleteSync(tc->pool_fence[0]);
        tc->pool_count--;
        memmove(tc->pool, tc->pool + 1, (size_t)tc->pool_count * sizeof tc->pool[0]);
        memmove(tc->pool_fence, tc->pool_fence + 1, (size_t)tc->pool_count * sizeof tc->pool_fence[0]);
        memmove(tc->pool_levels, tc->pool_levels + 1, (size_t)tc->pool_count * sizeof tc->pool_levels[0]);
    }
    bool pooled = tc->pool_count < POOL && !pool_over_with(tc, bytes);
    if (pooled) {
        tc->pool_levels[tc->pool_count] = levels;
        GLsync fence = NULL;
        if (tc->gl_thread) {
            fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            glFlush(); /* so the other context's wait can see it signal */
        }
        tc->pool_fence[tc->pool_count] = fence;
        tc->pool[tc->pool_count++] = tex;
    }
    if (tc->gl_thread)
        pthread_mutex_unlock(&tc->lock);
    return pooled;
}

static void drop_texture(bs_textures *tc, entry *e, bool keep)
{
    if (e->tex.id) {
        bool pooled = keep && pool_put(tc, e->tex, e->mips ? bs_image_mip_levels(e->tex.w, e->tex.h) : 1);
        if (!pooled) {
            GLuint id = e->tex.id;
            glDeleteTextures(1, &id);
        }
        tc->resident--;
        tc->resident_bytes -= e->bytes;
    }
    e->tex = (bs_texture){0};
}

void bs_textures_destroy(bs_textures *tc)
{
    if (!tc)
        return;
    pthread_mutex_lock(&tc->lock);
    tc->stop = true;
    pthread_cond_broadcast(&tc->work);
    pthread_cond_broadcast(&tc->up_work);
    pthread_mutex_unlock(&tc->lock);
    for (int i = 0; i < tc->thread_count; i++)
        pthread_join(tc->threads[i], NULL);
    if (tc->gl_thread) {
        pthread_join(tc->up_thread, NULL);
        tc->gl_thread = false; /* the pool is the loop's alone again */
        bs_upload_context_destroy(tc->up_ctx);
        tc->up_ctx = NULL;
    }
    /* The threads are done with the counts. */
    if (tc->thread_uploads || tc->loop_uploads)
        BS_LOG_I("ui", "art textures: %zu uploads (with mipmaps), %zu on the upload thread and %zu on the loop thread",
                 tc->thread_uploads + tc->loop_uploads, tc->thread_uploads, tc->loop_uploads);
    if (tc->batches)
        BS_LOG_I("ui",
                 "art textures, upload thread: %zu batches, each waited out on the GPU: %.2f ms mean, %.2f ms max a "
                 "batch",
                 tc->batches, tc->batch_ms_total / tc->batches, tc->batch_ms_max);
    if (tc->loop_frames)
        BS_LOG_I("ui",
                 "art textures, loop thread: %zu frames uploading, CPU %.2f ms mean, %.2f ms max a frame; "
                 "GPU about %.2f ms a MB (GL timestamps)",
                 tc->loop_frames, tc->loop_ms_total / tc->loop_frames, tc->loop_ms_max, tc->gpu_ms_per_mib);
    if (tc->loop_frames) {
        char line[1024];
        size_t len = 0;
        for (int k = 0; k < S_KINDS && len < sizeof line; k++)
            if (tc->steps[k].n)
                len += (size_t)snprintf(line + len, sizeof line - len, "%s%s %.3f/%.2f/%.2f (%zu)", len ? ", " : "",
                                        step_names[k], tc->steps[k].total / tc->steps[k].n,
                                        stat_p99(&tc->steps[k]), tc->steps[k].max, tc->steps[k].n);
        BS_LOG_I("ui", "art upload steps on the loop, ms mean/p99/max (count): %s; chunks up to %s",
                 line, tc->cap ? "fitted to the budget" : "256 KB (BIGSCREEN_EXP_UPLOAD_CAP=0)");
        len = 0;
        for (int k = 0; k < F_KINDS && len < sizeof line; k++)
            if (tc->frames_by[k].n)
                len += (size_t)snprintf(line + len, sizeof line - len,
                                        "%s%s %.2f mean, %.2f p99, %.2f max, %zu of %zu over by 0.5+ (%zu with new "
                                        "storage, worst +%.2f)",
                                        len ? "; " : "", frame_names[k], tc->frames_by[k].total / tc->frames_by[k].n,
                                        stat_p99(&tc->frames_by[k]), tc->frames_by[k].max, tc->over_by[k],
                                        tc->frames_by[k].n, tc->over_make[k], tc->over_max[k]);
        BS_LOG_I("ui", "art upload per frame on the loop (all its texture work, CPU ms): %s; GPU about %.2f, "
                       "CPU about %.2f ms a MB of chunks",
                 line, tc->gpu_ms_per_mib, tc->cpu_ms_per_mib);
    }
    if (tc->makes)
        BS_LOG_I("ui", "art textures: new storage %zu times, %.2f ms mean, %.2f ms max, over 1 ms %zu times, over 4 ms %zu",
                 tc->makes, tc->makes_ms_total / tc->makes, tc->makes_ms_max, tc->slow_makes[0], tc->slow_makes[1]);
    if (tc->lat_n) {
        qsort(tc->lat, tc->lat_n, sizeof *tc->lat, cmp_double);
        double sum = 0;
        for (size_t i = 0; i < tc->lat_n; i++)
            sum += tc->lat[i];
        BS_LOG_I("ui",
                 "art on screen ready after %.1f ms mean, p50 %.1f, p95 %.1f, max %.1f (%zu textures); "
                 "resident peak %.1f MB, decoded waiting peak %.1f MB, %zu decoded dropped unwanted",
                 sum / tc->lat_n, tc->lat[tc->lat_n / 2], tc->lat[tc->lat_n * 95 / 100], tc->lat[tc->lat_n - 1],
                 tc->lat_n, tc->resident_peak / MIB, tc->decoded_peak / MIB, tc->dropped);
    }
    if (tc->directed || tc->cancelled || tc->dropped_soon || tc->soon_held)
        BS_LOG_I("ui", "art prefetch (direction-aware): %zu loads cancelled out of the window, %zu decoded dropped "
                       "out of it, %zu frames a prefetch waited for room in the caps, %zu prefetched evicted to stay under the "
                       "cap",
                 tc->cancelled, tc->dropped_soon, tc->soon_held, tc->evicted_soon);
    if (tc->tiers)
        BS_LOG_I("ui", "art prefetch tiers: %zu deep loads taken back for visible or near art, %zu near uploads made room, "
                       "%zu deep uploads parked for art on screen",
                 tc->preempted, tc->near_room, tc->parked);
    free(tc->lat);
    free(tc->card_lat);
    for (int k = 0; k < S_KINDS; k++)
        free(tc->steps[k].v);
    for (int k = 0; k < F_KINDS; k++)
        free(tc->frames_by[k].v);
    if (tc->thread_uploads || tc->loop_uploads || tc->missing || tc->bad_files)
        BS_LOG_I("ui",
                 "art textures: %zu evicted off screen over the %d MB cap (loaded again when wanted), "
                 "%zu loads found no file yet (placeholder until the art is made), %zu a file that won't read or "
                 "decode; no upload is skipped or lost",
                 tc->evictions, (int)(bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h,
                                                       RESIDENT_CAP_MAX_FACTOR) >> 20),
                 tc->missing, tc->bad_files);
    if (tc->returns)
        BS_LOG_I("ui", "art after playback: %zu returns; in their first %d frames %zu new storage (worst %.2f ms), the "
                       "worst frame's texture work %.2f ms",
                 tc->returns, RETURN_FRAMES, tc->return_makes, tc->return_make_worst_ms, tc->return_frame_worst_ms);
    bs_ptr_list_clear(&tc->pinned, NULL);
    bs_art_io_log(); /* ticket 37: the art's time by stage, the pipeline's checks included */
    for (size_t i = 0; i < BUCKETS; i++) {
        for (entry *e = tc->buckets[i], *next; e; e = next) {
            next = e->next;
            drop_texture(tc, e, false);
            bs_image_free(&e->pixels);
            free(e->handle);
            free(e);
        }
    }
    for (; tc->frame_count; tc->frame_count--, tc->frame_first = (tc->frame_first + 1) % FRAMES)
        glDeleteSync(tc->frames[tc->frame_first].fence);
    if (tc->ring_tried) {
        for (int i = 0; i < FRAMES; i++)
            glDeleteQueries(2, tc->frames[i].q);
        glDeleteBuffers(1, &tc->ring); /* unmaps it */
    }
    bs_ptr_list_clear(&tc->waiting, NULL);
    bs_ptr_list_clear(&tc->trash, free); /* the loaders are gone */
    for (int i = 0; i < tc->pool_count; i++) {
        GLuint id = tc->pool[i].id;
        glDeleteTextures(1, &id);
        if (tc->pool_fence[i])
            glDeleteSync(tc->pool_fence[i]);
    }
    bs_ptr_list_clear(&tc->want_now, NULL);
    bs_ptr_list_clear(&tc->want_soon, NULL);
    bs_ptr_list_clear(&tc->want_near, NULL);
    pthread_mutex_destroy(&tc->lock);
    pthread_cond_destroy(&tc->work);
    pthread_cond_destroy(&tc->up_work);
    if (tc->own_store)
        bs_art_store_close(tc->store);
    free(tc->art_dir);
    free(tc);
}

/* ---- Asking ------------------------------------------------------------------- */

static entry *want(bs_textures *tc, const char *handle, bs_art_variant v, bs_fit_kind fit, bs_ptr_list *list,
                   bs_prefetch_tier tier)
{
    if (!tc->art_dir || !handle)
        return NULL;
    entry *e = find(tc, handle, v, fit, true);
    /* Once a frame, on the list of its first ask; a visible ask after a
     * prefetch's also goes on want_now, or the prefetch would wait behind
     * it as art on screen (UR-9; dispatch skips what isn't E_WANTED). */
    bool listed = e->listed == tc->frame + 1;
    if (e->state == E_WANTED && (!listed || (tier == BS_TIER_VISIBLE && e->tier != BS_TIER_VISIBLE))) {
        e->listed = tc->frame + 1;
        bs_ptr_list_push(list, e);
    }
    if (e->last_wanted != tc->frame) {
        e->rank = tc->asks++; /* its first ask this frame */
        e->tier = (unsigned char)tier;
    } else if ((unsigned char)tier < e->tier) {
        e->tier = (unsigned char)tier;
    }
    e->last_wanted = tc->frame;
    return e;
}

static const bs_texture *get_fit(bs_textures *tc, const char *handle, bs_art_variant v, bs_fit_kind fit)
{
    entry *e = want(tc, handle, v, fit, &tc->want_now, BS_TIER_VISIBLE);
    if (e) {
        /* For the log: from a card coming on screen to its art being ready
         * while it still is. */
        if (e->drawn != tc->frame && e->drawn != tc->frame + 1)
            e->asked_ms = 0;
        e->drawn = tc->frame + 1;
        if (e->state != E_READY && e->state != E_MISSING && !e->asked_ms) {
            e->asked_ms = tc->now_ms;
            e->card = false;
        }
        if (e->state != E_READY && e->state != E_MISSING)
            tc->shown_waiting++;
    }
    if (e && e->state == E_MISSING && !e->bad && tc->artwork) {
        /* On screen and not made yet: ahead of the off-screen art. Again
         * now and then, in case the pipeline wasn't asked for it yet or
         * its download failed and a later sync asks again. */
        double now = bs_mono_ms();
        if (!e->hurried_ms || now - e->hurried_ms >= HURRY_EVERY_MS) {
            e->hurried_ms = now;
            bs_artwork_hurry(tc->artwork, handle);
        }
    }
    return e && e->state == E_READY ? &e->tex : NULL;
}

const bs_texture *bs_textures_get(bs_textures *tc, const char *handle, bs_art_variant v)
{
    return get_fit(tc, handle, v, fit_kind(v));
}

const bs_texture *bs_textures_get_card_fit(bs_textures *tc, const char *handle, bs_art_variant v, bs_fit_kind fit)
{
    bool waiting = false;
    if (tc->art_dir && handle) {
        entry *e = find(tc, handle, v, fit, false);
        bool on = e && e->drawn && (e->drawn == tc->frame || e->drawn == tc->frame + 1); /* last frame, or this one */
        waiting = on && e->asked_ms > 0;
        tc->cards_shown += !on;
    }
    const bs_texture *tex = get_fit(tc, handle, v, fit);
    if (tc->art_dir && handle && fit != fit_kind(v)) {
        /* Search's poster while its own size loads: the grids' copy, if
         * it is on the GPU, drawn a little soft until then rather than
         * the placeholder, as when they shared one entry (before UR-15).
         * It isn't asked for, so it goes when the grids stop wanting it.
         * Its own then takes over without a second fade-in. */
        entry *e = find(tc, handle, v, fit, false);
        if (tex && e && e->borrowed) {
            e->borrowed = false;
            e->tex.ready_ms = 0;
        } else if (!tex && e) {
            entry *g = find(tc, handle, v, fit_kind(v), false);
            if (g && g->state == E_READY) {
                e->borrowed = true;
                return &g->tex;
            }
            e->borrowed = false; /* the placeholder shows: its own fades in */
        }
    }
    if (!tex && tc->art_dir && handle) {
        entry *e = find(tc, handle, v, fit, false);
        if (e && e->state != E_MISSING) {
            tc->card_frames_bare++;
            if (!waiting && e->asked_ms > 0) { /* came on screen without its art */
                tc->cards_bare++;
                e->card = true;
            }
        }
    }
    return tex;
}

const bs_texture *bs_textures_get_card(bs_textures *tc, const char *handle, bs_art_variant v)
{
    return bs_textures_get_card_fit(tc, handle, v, fit_kind(v));
}

void bs_textures_read_counts(bs_textures *tc, bs_textures_counts *out)
{
    *out = (bs_textures_counts){0};
    if (!tc)
        return;
    out->cards_shown = tc->cards_shown;
    out->cards_bare = tc->cards_bare;
    out->card_frames_bare = tc->card_frames_bare;
    out->cards_ready = tc->card_lat_n;
    out->upload_max_ms = tc->upload_max[0];
    out->upload_max_any_ms = tc->upload_max[1];
    tc->upload_max[0] = tc->upload_max[1] = 0;
    out->returns = tc->returns;
    out->return_frames = tc->return_frames;
    out->return_makes = tc->return_makes;
    out->return_make_max_ms = tc->return_make_max_ms;
    out->return_frame_max_ms = tc->return_frame_max_ms;
    out->return_storage_ms = tc->return_storage_max_ms;
    tc->return_make_max_ms = tc->return_frame_max_ms = 0;
    tc->return_storage_max_ms = -1;
}

size_t bs_textures_card_latencies(const bs_textures *tc, size_t from, size_t to, double *out, size_t max)
{
    size_t n = 0;
    for (size_t i = from; tc && i < to && i < tc->card_lat_n && n < max; i++)
        out[n++] = tc->card_lat[i];
    return n;
}

void bs_textures_set_artwork(bs_textures *tc, bs_artwork *artwork) { tc->artwork = artwork; }

bool bs_textures_directed(const bs_textures *tc) { return tc->directed; }

void bs_textures_ask_fit(bs_textures *tc, const char *handle, bs_art_variant v, bs_fit_kind fit)
{
    want(tc, handle, v, fit, &tc->want_now, BS_TIER_VISIBLE);
}

void bs_textures_prefetch_fit(bs_textures *tc, const char *handle, bs_art_variant v, bs_fit_kind fit)
{
    want(tc, handle, v, fit, &tc->want_soon, BS_TIER_DEEP);
}

void bs_textures_prefetch_near_fit(bs_textures *tc, const char *handle, bs_art_variant v, bs_fit_kind fit)
{
    if (!tc->tiers || !tc->directed) {
        bs_textures_prefetch_fit(tc, handle, v, fit);
        return;
    }
    entry *e = want(tc, handle, v, fit, &tc->want_near, BS_TIER_NEAR);
    if (e)
        e->near_at = tc->frame + 1;
}

void bs_textures_ask(bs_textures *tc, const char *handle, bs_art_variant v)
{
    bs_textures_ask_fit(tc, handle, v, fit_kind(v));
}

void bs_textures_prefetch(bs_textures *tc, const char *handle, bs_art_variant v)
{
    bs_textures_prefetch_fit(tc, handle, v, fit_kind(v));
}

void bs_textures_prefetch_near(bs_textures *tc, const char *handle, bs_art_variant v)
{
    bs_textures_prefetch_near_fit(tc, handle, v, fit_kind(v));
}

static void art_ready_entry(entry *e)
{
    if (e && e->state == E_MISSING)
        e->state = E_WANTED;
    else if (e && e->state == E_QUEUED)
        e->recheck = true;
}

void bs_textures_art_ready(bs_textures *tc, const char *handle)
{
    for (int v = 0; v < BS_ART_VARIANT_COUNT; v++)
        art_ready_entry(find(tc, handle, (bs_art_variant)v, fit_kind((bs_art_variant)v), false));
    art_ready_entry(find(tc, handle, BS_ART_CARD, BS_FIT_SEARCH_CARD, false)); /* Search's own copy */
}

/* ---- Each frame ----------------------------------------------------------------- */

/* The upload thread's staging buffer: made once, mapped for good
 * where GL_ARB_buffer_storage is; NULL map = written with glBufferSubData. */
static bool up_ring_ready(bs_textures *tc)
{
    if (tc->up_ring_tried)
        return tc->up_ring != 0;
    tc->up_ring_tried = true;
    glGenBuffers(1, &tc->up_ring);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, tc->up_ring);
    if (epoxy_gl_version() >= 44 || epoxy_has_gl_extension("GL_ARB_buffer_storage")) {
        GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glBufferStorage(GL_PIXEL_UNPACK_BUFFER, UP_RING_BYTES, NULL, flags);
        tc->up_map = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, UP_RING_BYTES, flags);
    }
    if (!tc->up_map) {
        glDeleteBuffers(1, &tc->up_ring);
        glGenBuffers(1, &tc->up_ring);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, tc->up_ring);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, UP_RING_BYTES, NULL, GL_STREAM_DRAW);
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    tc->up_head = 0;
    return tc->up_ring != 0;
}

/* Waits for everything the upload thread issued. */
static void up_wait_gpu(void)
{
    GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    GLenum waited;
    do /* complete, however long it takes: the loop must never sample a half-written texture */
        waited = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
    while (waited == GL_TIMEOUT_EXPIRED);
    if (waited == GL_WAIT_FAILED)
        glFinish();
    glDeleteSync(fence);
}

/* The GL work of an upload on the upload thread: a texture with the image
 * (level 0) and its mipmaps, if it has any (pool under the lock). */
static GLuint gl_upload(bs_textures *tc, entry *e)
{
    const bs_image *img = &e->pixels;
    bool storage = tc->up_storage;
    int levels = e->mips ? bs_image_mip_levels(img->w, img->h) : 1;
    GLuint id = 0;
    GLsync fence = NULL;
    if (tc->gl_thread)
        pthread_mutex_lock(&tc->lock);
    for (int i = 0; storage && i < tc->pool_count; i++) {
        if (tc->pool[i].w == img->w && tc->pool[i].h == img->h && tc->pool_levels[i] == levels) {
            id = tc->pool[i].id;
            fence = tc->pool_fence[i];
            tc->pool_count--;
            tc->pool[i] = tc->pool[tc->pool_count];
            tc->pool_fence[i] = tc->pool_fence[tc->pool_count];
            tc->pool_levels[i] = tc->pool_levels[tc->pool_count];
            break;
        }
    }
    if (tc->gl_thread)
        pthread_mutex_unlock(&tc->lock);
    if (fence) { /* the loop's last frames with it are done before we write */
        glWaitSync(fence, 0, GL_TIMEOUT_IGNORED);
        glDeleteSync(fence);
    }
    bool reused = id != 0;
    if (!reused)
        glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    if (!reused && storage) {
        /* Immutable storage for the whole mip chain. */
        double m0 = bs_mono_ms();
        glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, img->w, img->h);
        count_make(tc, bs_mono_ms() - m0);
    }
    /* RGBA8 (the loader expanded RGB), so the driver copies rather than
     * converts. Through a pixel buffer: the driver only copies the bytes
     * into it, and the copy into the (tiled) texture happens on the GPU.
     * Straight from client memory, Mesa tiles on the CPU: 1.5-5 ms per
     * poster here. The staging buffer is free again after each batch's
     * wait; what doesn't fit in what is left of it (a batch of 4K
     * backdrops), or if it can't be made, gets a buffer of its own rather
     * than a wait on the GPU mid-batch. */
    size_t n = (size_t)img->w * img->h * 4, off = 0;
    GLuint pbo = 0;
    if (up_ring_ready(tc) && tc->up_head + n <= UP_RING_BYTES) {
        off = tc->up_head;
        tc->up_head = (tc->up_head + n + RING_ALIGN - 1) / RING_ALIGN * RING_ALIGN;
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, tc->up_ring);
        if (tc->up_map)
            memcpy(tc->up_map + off, img->px, n);
        else
            glBufferSubData(GL_PIXEL_UNPACK_BUFFER, (GLintptr)off, (GLsizeiptr)n, img->px);
    } else {
        glGenBuffers(1, &pbo);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)n, img->px, GL_STREAM_DRAW);
    }
    const void *at = (const void *)(uintptr_t)off;
    if (storage)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img->w, img->h, GL_RGBA, GL_UNSIGNED_BYTE, at);
    else
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img->w, img->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, at);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (pbo)
        glDeleteBuffers(1, &pbo);
    if (levels > 1) /* the GPU makes the rest */
        glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return id;
}


/* ---- Uploads on the loop thread ----------------------------------------------- */

/* Decoded pixels done with: freed by a loader (BIGSCREEN_EXP_UPLOAD_CAP),
 * else here. */
static void free_pixels(bs_textures *tc, bs_image *img)
{
    if (!img->px)
        return;
    double t0 = bs_mono_ms();
    if (tc->cap && tc->thread_count) {
        pthread_mutex_lock(&tc->lock);
        bs_ptr_list_push(&tc->trash, img->px);
        pthread_cond_signal(&tc->work);
        pthread_mutex_unlock(&tc->lock);
        *img = (bs_image){0};
    } else {
        bs_image_free(img);
    }
    stat_add(&tc->steps[S_FREE], bs_mono_ms() - t0);
}

/* A new estimate from a sample; a stall (the thread preempted) is clipped,
 * as it says little about the next step. */
static double estimate(double est, double sample, double weight)
{
    if (sample > 2 * est + 0.05)
        sample = 2 * est + 0.05;
    return (1 - weight) * est + weight * sample;
}

/* The staging ring, made the first time the loop has art to upload; false
 * if it can't be (then nothing uploads: logged). */
static bool ring_ready(bs_textures *tc)
{
    if (tc->ring_tried)
        return tc->ring != 0;
    tc->ring_tried = true;
    tc->storage = epoxy_gl_version() >= 42 || epoxy_has_gl_extension("GL_ARB_texture_storage");
    tc->gpu_ms_per_mib = GPU_MS_PER_MIB_PRIOR;
    for (int i = 0; i < FRAMES; i++)
        glGenQueries(2, tc->frames[i].q);
    glGenBuffers(1, &tc->ring);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, tc->ring);
    if (epoxy_gl_version() >= 44 || epoxy_has_gl_extension("GL_ARB_buffer_storage")) {
        /* Mapped once for good, coherent: a chunk is a memcpy and the copy
         * into the texture reads it on the GPU. */
        GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glBufferStorage(GL_PIXEL_UNPACK_BUFFER, RING_BYTES, NULL, flags);
        tc->ring_map = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, RING_BYTES, flags);
    }
    if (!tc->ring_map) {
        /* Mapped per chunk, unsynchronised: the fences say what's free. */
        glDeleteBuffers(1, &tc->ring);
        glGenBuffers(1, &tc->ring);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, tc->ring);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, RING_BYTES, NULL, GL_STREAM_DRAW);
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (!tc->ring) {
        BS_LOG_E("ui", "no pixel buffer to upload art through: no art");
        return false;
    }
    BS_LOG_I("ui", "art staged through a %u MB pixel buffer, %s", RING_BYTES >> 20,
             tc->ring_map ? "mapped for good (GL_ARB_buffer_storage)" : "mapped a chunk at a time");
    return true;
}

/* n bytes of the ring for this frame's chunk, at *off; false if the
 * frames still on the GPU hold too much of it. */
static bool ring_take(bs_textures *tc, struct up_frame *f, size_t n, size_t *off)
{
    n = (n + RING_ALIGN - 1) / RING_ALIGN * RING_ALIGN;
    size_t head = tc->ring_head, skip = 0;
    if (head + n > RING_BYTES) { /* wrap: the end is left unused until this frame retires */
        skip = RING_BYTES - head;
        head = 0;
    }
    if (tc->ring_used + skip + n > RING_BYTES)
        return false;
    tc->ring_used += skip + n;
    f->ring_bytes += skip + n;
    tc->ring_head = head + n;
    *off = head;
    return true;
}

/* A dropped texture of this size and mip levels in the pool, or -1. */
static int pooled(const bs_textures *tc, int w, int h, int levels)
{
    for (int i = 0; tc->storage && i < tc->pool_count; i++)
        if (tc->pool[i].w == w && tc->pool[i].h == h && tc->pool_levels[i] == levels)
            return i;
    return -1;
}

/* Whether x should upload before b, directed (BIGSCREEN_EXP_PREFETCH): on
 * screen in the last frame first, then wanted most lately, then in the
 * order asked (the painters ask nearest first). */
static bool sooner(const bs_textures *tc, const entry *x, const entry *b)
{
    bool xv = x->drawn >= tc->frame, bv = b->drawn >= tc->frame;
    if (xv != bv)
        return xv;
    /* Tiers: then art about to scroll in (asked for as near in the last
     * frame), then deeper prefetches. */
    bool xn = tc->tiers && x->near_at >= tc->frame, bn = tc->tiers && b->near_at >= tc->frame;
    if (!xv && xn != bn)
        return xn;
    if (x->last_wanted != b->last_wanted)
        return x->last_wanted > b->last_wanted;
    return x->rank < b->rank;
}

/* Tiers: an upload's tier now (visible in the last frame, near, deep). */
static bs_prefetch_tier tier_of(const bs_textures *tc, const entry *e)
{
    return e->drawn >= tc->frame ? BS_TIER_VISIBLE : e->near_at >= tc->frame ? BS_TIER_NEAR : BS_TIER_DEEP;
}

static bool visible_waiting(const bs_textures *tc)
{
    for (size_t i = 0; i < tc->waiting.count; i++)
        if (((const entry *)tc->waiting.items[i])->drawn >= tc->frame)
            return true;
    return false;
}

static bool over_cap_with(const bs_textures *tc, size_t bytes);
static size_t cap_bytes(const bs_textures *tc);
static bool make_room(bs_textures *tc, size_t need);

/* The waiting texture to upload next: on screen most lately, then wanted
 * most lately (prefetched); NULL if none, or if it would need new storage
 * and `fresh` is false. */
static entry *next_waiting(bs_textures *tc, bool fresh)
{
    if (!tc->waiting.count)
        return NULL;
    size_t best = 0;
    for (size_t i = 1; i < tc->waiting.count; i++) {
        const entry *x = tc->waiting.items[i], *b = tc->waiting.items[best];
        if (tc->directed ? sooner(tc, x, b)
                         : x->drawn > b->drawn || (x->drawn == b->drawn && x->last_wanted > b->last_wanted))
            best = i;
    }
    entry *e = tc->waiting.items[best];
    if (e->state == E_UPLOADING) { /* parked part way (tiers): its storage is made */
        tc->waiting.items[best] = tc->waiting.items[--tc->waiting.count];
        return e;
    }
    /* Directed: prefetched art waits rather than take the resident cap's
     * last room (eviction would then hit art wanted lately). With tiers,
     * near art first makes room by evicting art nobody wanted in the last
     * RECENT_FRAMES. */
    if (tc->directed && e->drawn < tc->frame && over_cap_with(tc, e->bytes)) {
        bool near = tc->tiers && e->near_at >= tc->frame;
        if (!near || tc->frame < tc->room_next)
            return NULL;
        if (!make_room(tc, tc->resident_bytes + e->bytes - cap_bytes(tc))) {
            tc->room_next = tc->frame + ROOM_RETRY_FRAMES;
            return NULL;
        }
        tc->near_room++;
        if (over_cap_with(tc, e->bytes))
            return NULL;
    }
    if (!fresh && pooled(tc, e->pixels.w, e->pixels.h, e->levels) < 0)
        return NULL;
    tc->waiting.items[best] = tc->waiting.items[--tc->waiting.count];
    return e;
}

/* Its texture, with storage for every level (a dropped one of the same
 * size if there is one: making storage is the costly part, 1-3 ms under
 * Mesa). True if it made new storage. */
static bool start_upload(bs_textures *tc, entry *e)
{
    const bs_image *img = &e->pixels;
    GLuint id = 0;
    int i = pooled(tc, img->w, img->h, e->levels);
    if (i >= 0) {
        id = tc->pool[i].id; /* one context: no fence to wait on */
        tc->pool_count--;
        tc->pool[i] = tc->pool[tc->pool_count];
        tc->pool_fence[i] = tc->pool_fence[tc->pool_count];
        tc->pool_levels[i] = tc->pool_levels[tc->pool_count];
    }
    bool reused = id != 0;
    if (!reused)
        glGenTextures(1, &id);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); /* NULL below is "no pixels", not an offset */
    glBindTexture(GL_TEXTURE_2D, id);
    if (!reused && tc->storage)
        glTexStorage2D(GL_TEXTURE_2D, e->levels, GL_RGBA8, img->w, img->h);
    for (int l = 0; !tc->storage && l < e->levels; l++) {
        int w = img->w >> l > 0 ? img->w >> l : 1, h = img->h >> l > 0 ? img->h >> l : 1;
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, e->levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, e->levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    e->tex = (bs_texture){.id = id, .w = img->w, .h = img->h};
    e->state = E_UPLOADING;
    e->up_level = e->up_row = 0;
    tc->resident++;
    tc->resident_bytes += e->bytes; /* the pixels' bytes: the texture's */
    if (tc->resident_bytes > tc->resident_peak)
        tc->resident_peak = tc->resident_bytes;
    return !reused;
}

/* Ticket 27: on winbox (NVIDIA) the first new storage of the first
 * session after install took 26-37 ms, a driver warm-up, and it fell on
 * the frame that made the first art. Before the first frame, this makes
 * one small texture the way art is made (RGBA8 storage with its mip
 * chain, then rows copied in from the staging buffer) and deletes it, so
 * the driver has warmed up before the first art. Not in the idle prewarm:
 * the first idle moment comes after the first screen's fade-in, about
 * 0.5 s after the first art's upload. Only when the loop uploads: the
 * upload thread makes storage in its own context, off the loop. Nothing
 * is on the GPU yet, so the staging ring is free; a buffer of its own
 * otherwise. BIGSCREEN_EXP_STORAGE_WARMUP=0 turns it off. */
#define WARM_SIDE 256

static void warm_up_storage(bs_textures *tc)
{
    tc->warmed = true;
    if (tc->gl_thread || !env_on("BIGSCREEN_EXP_STORAGE_WARMUP") || !ring_ready(tc))
        return;
    int levels = bs_image_mip_levels(WARM_SIDE, WARM_SIDE);
    size_t n = (size_t)WARM_SIDE * WARM_SIDE * 4;
    double t0 = bs_mono_ms();
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); /* NULL below is "no pixels", not an offset */
    glBindTexture(GL_TEXTURE_2D, id);
    if (tc->storage)
        glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, WARM_SIDE, WARM_SIDE);
    for (int l = 0; !tc->storage && l < levels; l++) {
        int side = WARM_SIDE >> l > 0 ? WARM_SIDE >> l : 1;
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, side, side, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    double t1 = bs_mono_ms();
    uint8_t *zeros = bs_xcalloc(1, n);
    GLuint pbo = 0;
    size_t off = 0;
    bool ring = tc->frame_count == 0 && tc->ring_used == 0 && tc->ring_head + n <= RING_BYTES;
    if (ring) {
        off = tc->ring_head;
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, tc->ring);
        if (tc->ring_map)
            memcpy(tc->ring_map + off, zeros, n);
        else
            glBufferSubData(GL_PIXEL_UNPACK_BUFFER, (GLintptr)off, (GLsizeiptr)n, zeros);
    } else {
        glGenBuffers(1, &pbo);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)n, zeros, GL_STREAM_DRAW);
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WARM_SIDE, WARM_SIDE, GL_RGBA, GL_UNSIGNED_BYTE,
                    (const void *)(uintptr_t)off);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (pbo)
        glDeleteBuffers(1, &pbo);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDeleteTextures(1, &id);
    double t2 = bs_mono_ms();
    free(zeros);
    BS_LOG_I("ui", "art storage warmed up before the first frame: new storage %.2f ms, first copy %.2f ms "
                   "(%dx%d, %d levels, %s)",
             t1 - t0, t2 - t1, WARM_SIDE, WARM_SIDE, levels, ring ? "staging ring" : "own buffer");
}

/* Ticket 57: on winbox (NVIDIA) the first card's new storage at
 * launch took 21-40 ms (a 240x360 poster with mips), even after
 * warm_up_storage: the driver's first storage of that size. Once the
 * first frame is on screen, storage of the size Home's first poster and
 * landscape cards decode at on this framebuffer (texture_rules.h), with
 * their mip chains, is made and pooled, where those uploads take it. The
 * first frame doesn't wait for it, and the art for it is still decoding
 * on the loaders meanwhile (asked for at the first frame's end). Only
 * when the loop uploads: the upload thread makes storage off the loop.
 * BIGSCREEN_EXP_FIRST_STORAGE=0 turns it off. */
static const struct {
    bs_art_variant variant;
    int w, h; /* the standard file (artwork.h) */
    const char *name;
} first_cards[2] = {
    {BS_ART_CARD, BS_ART_POSTER_W, BS_ART_POSTER_H, "poster"},
    {BS_ART_LANDSCAPE, BS_ART_LANDSCAPE_W, BS_ART_LANDSCAPE_H, "landscape"},
};

void bs_textures_first_frame_shown(bs_textures *tc)
{
    if (tc->first_made)
        return;
    tc->first_made = true;
    if (!tc->first_storage || tc->gl_thread || !tc->storage || tc->fb_w <= 0 || tc->fb_h <= 0) {
        BS_LOG_I("ui", "art: no storage made for the first cards (%s)",
                 !tc->first_storage ? "BIGSCREEN_EXP_FIRST_STORAGE=0"
                 : tc->gl_thread    ? "the upload thread makes it"
                 : !tc->storage     ? "no texture storage"
                                    : "no framebuffer yet");
        return;
    }
    char line[256];
    size_t len = 0;
    double t0 = bs_mono_ms();
    for (int k = 0; k < 2; k++) {
        double m0 = bs_mono_ms();
        int w, h;
        bs_fit_decoded_size(BS_FIT_CARD, first_cards[k].w, first_cards[k].h, tc->fb_w, tc->fb_h, tc->fit, &w, &h);
        int levels = bs_image_mip_levels(w, h);
        GLuint id = 0;
        glGenTextures(1, &id);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); /* the pixel below is client memory */
        glBindTexture(GL_TEXTURE_2D, id);
        glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, w, h);
        /* A pixel into each level, so a driver that allocates lazily does
         * it now. The upload that takes it overwrites every row of every
         * level, and it is drawn only once that upload's fence has
         * signalled, as any pooled texture. */
        static const uint8_t px[4] = {0, 0, 0, 255};
        for (int l = 0; l < levels; l++)
            glTexSubImage2D(GL_TEXTURE_2D, l, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glBindTexture(GL_TEXTURE_2D, 0);
        if (pool_put(tc, (bs_texture){.id = id, .w = w, .h = h}, levels)) {
            tc->first_ids[k] = id;
        } else {
            glDeleteTextures(1, &id);
        }
        len += (size_t)snprintf(line + len, sizeof line - len, "%s%s %dx%d (%d levels) %.2f ms", len ? ", " : "",
                                first_cards[k].name, w, h, levels, bs_mono_ms() - m0);
    }
    glFlush(); /* start it now, while the loop waits for the art */
    BS_LOG_I("ui", "art: storage for the first cards made and pooled after the first frame, before any card upload, "
                   "in %.2f ms: %s",
             bs_mono_ms() - t0, line);
}

/* Ticket 57: each first-card kind's first upload on the loop, logged: the
 * storage made after the first frame taken, or new storage made. */
static void note_first_card(bs_textures *tc, const entry *e, bool made, double took)
{
    for (int k = 0; k < 2; k++) {
        if (e->variant != first_cards[k].variant || e->fit != BS_FIT_CARD || tc->first_logged[k])
            continue;
        tc->first_logged[k] = true;
        if (!made && tc->first_ids[k] && e->tex.id == tc->first_ids[k])
            BS_LOG_I("ui", "art: the first %s card's upload took the storage made after the first frame (%dx%d), "
                           "no new storage",
                     first_cards[k].name, e->pixels.w, e->pixels.h);
        else
            BS_LOG_I("ui", "art: the first %s card's upload %s %.2f ms (%dx%d%s)", first_cards[k].name,
                     made ? "made new storage" : "took other pooled storage", took, e->pixels.w, e->pixels.h,
                     e->levels > 1 ? " with mips" : "");
        tc->first_ids[k] = 0;
    }
}

/* The next rows of tc->cur's current level, at most max_bytes (at least
 * a row), staged and copied into the texture; false if the ring is full. */
static bool upload_chunk(bs_textures *tc, struct up_frame *f, size_t max_bytes)
{
    double t0 = bs_mono_ms();
    entry *e = tc->cur;
    bool first = e->up_level == 0 && e->up_row == 0;
    int l = e->up_level;
    int w = e->pixels.w >> l > 0 ? e->pixels.w >> l : 1, h = e->pixels.h >> l > 0 ? e->pixels.h >> l : 1;
    size_t row = (size_t)w * 4;
    int rows = (int)(max_bytes / row);
    if (rows < 1)
        rows = 1;
    if (rows > h - e->up_row)
        rows = h - e->up_row;
    size_t n = row * (size_t)rows, off;
    if (!ring_take(tc, f, n, &off))
        return false;
    const uint8_t *src =
        e->pixels.px + bs_image_mip_offset(e->pixels.w, e->pixels.h, l) + row * (size_t)e->up_row;
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, tc->ring);
    void *dst = tc->ring_map ? tc->ring_map + off
                             : glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, (GLintptr)off, (GLsizeiptr)n,
                                                GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT |
                                                    GL_MAP_UNSYNCHRONIZED_BIT);
    if (dst) {
        memcpy(dst, src, n);
        if (!tc->ring_map)
            glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
    } else {
        glBufferSubData(GL_PIXEL_UNPACK_BUFFER, (GLintptr)off, (GLsizeiptr)n, src);
    }
    double t1 = bs_mono_ms();
    glBindTexture(GL_TEXTURE_2D, e->tex.id);
    glTexSubImage2D(GL_TEXTURE_2D, l, 0, e->up_row, w, rows, GL_RGBA, GL_UNSIGNED_BYTE,
                    (const void *)(uintptr_t)off);
    double t2 = bs_mono_ms();
    stat_add(&tc->steps[S_COPY], t1 - t0);
    stat_add(&tc->steps[S_SUB], t2 - t1);
    bs_art_io_add(e->io_slot, BS_ART_IO_UPLOAD, (uint64_t)((t2 - t0) * 1e6));
    stat_add(&tc->steps[first ? S_FIRST : S_CHUNK], t2 - t0);
    /* The chunks' CPU rate, and what a first chunk costs beyond it (a
     * driver may allocate the storage there). */
    double rate_ms = (double)n / MIB * tc->cpu_ms_per_mib;
    if (first)
        tc->first_ms = estimate(tc->first_ms, t2 - t0 > rate_ms ? t2 - t0 - rate_ms : 0, 0.2);
    else
        tc->cpu_ms_per_mib = estimate(tc->cpu_ms_per_mib, (t2 - t0) / ((double)n / MIB), 0.1);
    f->bytes += n;
    e->up_row += rows;
    if (e->up_row == h) {
        e->up_level++;
        e->up_row = 0;
    }
    if (e->up_level == e->levels) { /* all of it: drawn once this frame's fence signals */
        free_pixels(tc, &e->pixels);
        tc->decoded_bytes -= e->bytes;
        e->job_next = f->done;
        f->done = e;
        tc->cur = NULL;
    }
    return true;
}

/* Frames whose fence has signalled: their textures can be drawn, their
 * ring space reused, and their GPU time is known. */
static void retire_frames(bs_textures *tc, double now_ms, int max)
{
    double began = bs_mono_ms();
    for (int done = 0; tc->frame_count && done < max; done++) {
        struct up_frame *f = &tc->frames[tc->frame_first];
        GLenum r = glClientWaitSync(f->fence, 0, 0);
        if (r == GL_TIMEOUT_EXPIRED)
            break;
        if (r == GL_WAIT_FAILED) /* can't happen with a valid fence; be sure anyway */
            glFinish();
        glDeleteSync(f->fence);
        GLint have = 0;
        glGetQueryObjectiv(f->q[1], GL_QUERY_RESULT_AVAILABLE, &have);
        if (have && f->bytes) {
            GLuint64 t0 = 0, t1 = 0;
            glGetQueryObjectui64v(f->q[0], GL_QUERY_RESULT, &t0);
            glGetQueryObjectui64v(f->q[1], GL_QUERY_RESULT, &t1);
            double per_mib = (double)(t1 - t0) / 1e6 / ((double)f->bytes / MIB);
            if (t1 >= t0 && per_mib < 50.0) /* else a stall elsewhere, not the copy */
                tc->gpu_ms_per_mib = 0.8 * tc->gpu_ms_per_mib + 0.2 * per_mib;
        }
        for (entry *e = f->done; e; e = e->job_next) {
            became_ready(tc, e, now_ms);
            tc->loop_uploads++;
        }
        tc->ring_used -= f->ring_bytes;
        if (!tc->ring_used)
            tc->ring_head = 0;
        tc->frame_first = (tc->frame_first + 1) % FRAMES;
        tc->frame_count--;
    }
    stat_add(&tc->steps[S_RETIRE], bs_mono_ms() - began);
}

/* This frame's chunk size: with BIGSCREEN_EXP_UPLOAD_CAP, what its
 * measured CPU and GPU time a MB fit in CHUNK_TARGET_MS or a quarter of the
 * budget (32-256 KB), so a frame fills its budget in several small steps. */
static size_t chunk_bytes(const bs_textures *tc, double budget_ms)
{
    if (!tc->cap)
        return CHUNK_BYTES;
    double target = budget_ms / 4 < CHUNK_TARGET_MS ? budget_ms / 4 : CHUNK_TARGET_MS;
    double n = target / (tc->cpu_ms_per_mib + tc->gpu_ms_per_mib) * MIB;
    return n >= CHUNK_BYTES ? CHUNK_BYTES : n <= CHUNK_MIN_BYTES ? CHUNK_MIN_BYTES : (size_t)n;
}

/* The ms the next chunk of `bytes` is expected to take; a texture's first
 * chunk costs more (a driver may allocate the storage then). */
static double chunk_ms(const bs_textures *tc, size_t bytes)
{
    double ms = (double)bytes / MIB * (tc->cpu_ms_per_mib + tc->gpu_ms_per_mib);
    const entry *e = tc->cur;
    if (e && e->up_level == 0 && e->up_row == 0)
        ms += tc->first_ms;
    return ms;
}

/* This frame's uploads: chunks until CPU time plus estimated GPU time
 * reaches budget_ms, after at least one step (a chunk, or a texture's
 * storage). Without the cap, new storage is made only as a frame's first
 * step, so at most once a frame and never on top of chunks.
 *
 * With BIGSCREEN_EXP_UPLOAD_CAP the budget holds for each step, not only
 * for their sum: the time since t0_frame (finished loads taken, frames
 * retired) counts; a step is taken only if its estimate (measured: chunks
 * a MB, a first chunk, new storage) fits what is left; chunks are sized to
 * a fraction of the budget; and new storage needs a frame that hasn't
 * spent a quarter of its budget, and its estimate to fit what is left;
 * storage that doesn't fit is made alone in its frame, at most once in as
 * many frames as it takes budgets (STARVE_FRAMES at most), so art still
 * comes while things move. Later in a frame, new storage is made if its
 * estimate fits what is left (bs_fit_may_make_storage): a poster's, about
 * 0.1 ms, after a poster's chunks. First-step-only held a first pass down
 * the Movies grid to one new texture a frame. */
static void loop_uploads(bs_textures *tc, double t0_frame, double now_ms, double budget_ms)
{
    if (tc->frame_count)
        retire_frames(tc, now_ms, tc->cap ? RETIRE_MAX : FRAMES);
    if ((!tc->cur && !tc->waiting.count) || tc->frame_count == FRAMES)
        return;
    if (!ring_ready(tc)) { /* logged: the cards keep their placeholders */
        for (size_t i = 0; i < tc->waiting.count; i++) {
            entry *e = tc->waiting.items[i];
            free_pixels(tc, &e->pixels);
            tc->decoded_bytes -= e->bytes;
            e->state = E_MISSING;
        }
        tc->waiting.count = 0;
        return;
    }
    double t0 = bs_mono_ms();
    double base = tc->cap ? t0_frame : t0;
    struct up_frame *f = &tc->frames[(tc->frame_first + tc->frame_count) % FRAMES];
    f->bytes = f->ring_bytes = 0;
    f->done = NULL;
    glQueryCounter(f->q[0], GL_TIMESTAMP);
    bool stepped = false;
    size_t chunk = chunk_bytes(tc, budget_ms);
    for (;;) {
        double cost = bs_mono_ms() - base + (double)f->bytes / MIB * tc->gpu_ms_per_mib;
        if (stepped && cost >= budget_ms)
            break;
        if (tc->tiers && tc->cur && tier_of(tc, tc->cur) == BS_TIER_DEEP && visible_waiting(tc)) {
            /* A deep prefetch part way up makes way for art on screen,
             * and goes on later from where it stopped. */
            bs_ptr_list_push(&tc->waiting, tc->cur);
            tc->cur = NULL;
            tc->parked++;
        }
        if (!tc->cur) {
            bool fresh = !stepped, alone = false;
            if (tc->cap && !stepped) {
                /* Storage costlier than the budget (iris at 4K: 2-3 ms) is
                 * spread out: at most one in so many frames that on average
                 * it fits, in a frame of its own. */
                uint64_t every = (uint64_t)(tc->make_ms / budget_ms) + 1;
                alone = tc->make_ms > budget_ms - cost;
                fresh = bs_fit_may_make_storage(true, tc->storage_later, cost, budget_ms, tc->make_ms) &&
                        (!alone || tc->made_frame + (every < STARVE_FRAMES ? every : STARVE_FRAMES) <= tc->frame + 1);
            } else if (tc->cap) {
                /* Later in the frame: the median of the last few, so the
                 * odd slow one doesn't shut posters' 0.1 ms out for long. */
                size_t known = tc->make_recent_n < MAKE_RECENT ? tc->make_recent_n : MAKE_RECENT;
                double recent = known ? bs_fit_median(tc->make_recent, known) : tc->make_ms;
                fresh = bs_fit_may_make_storage(false, tc->storage_later, cost, budget_ms, recent);
            }
            tc->cur = next_waiting(tc, fresh);
            if (!tc->cur)
                break;
            if (tc->cur->state == E_UPLOADING)
                continue; /* resumed */
            double m0 = bs_mono_ms();
            bool made = start_upload(tc, tc->cur);
            double took = bs_mono_ms() - m0;
            stat_add(&tc->steps[made ? S_MAKE : S_REUSE], took);
            bs_art_io_add(tc->cur->io_slot, BS_ART_IO_UPLOAD, (uint64_t)(took * 1e6));
            if (made) {
                count_make(tc, took);
                note_make(tc, tc->cur, took);
                tc->make_ms = estimate(tc->make_ms, took, 0.2);
                tc->make_recent[tc->make_recent_n++ % MAKE_RECENT] = took;
                tc->made_frame = tc->frame + 1;
            }
            note_first_card(tc, tc->cur, made, took);
            stepped = true;
            if (made && alone)
                break;
            continue;
        }
        size_t n = chunk;
        if (tc->cap && stepped && cost + chunk_ms(tc, n) > budget_ms) {
            /* A smaller last chunk, to what is left of the budget. */
            double left = budget_ms - cost - chunk_ms(tc, 0); /* a first chunk's extra */
            n = left > 0 ? (size_t)(left / (tc->cpu_ms_per_mib + tc->gpu_ms_per_mib) * MIB) : 0;
            if (n < CHUNK_MIN_BYTES)
                break;
        }
        if (!upload_chunk(tc, f, n))
            break;
        stepped = true;
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (f->bytes) {
        glQueryCounter(f->q[1], GL_TIMESTAMP);
        f->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        tc->frame_count++;
    }
    double took = bs_mono_ms() - t0;
    tc->loop_frames++;
    tc->loop_ms_total += took;
    if (took > tc->loop_ms_max)
        tc->loop_ms_max = took;
}

static void *upload_main(void *arg)
{
    bs_textures *tc = arg;
    bool current = bs_upload_context_make_current(tc->up_ctx);
    pthread_mutex_lock(&tc->lock);
    tc->up_started = current ? 1 : -1;
    pthread_cond_broadcast(&tc->up_work);
    if (!current) {
        pthread_mutex_unlock(&tc->lock);
        bs_upload_context_release(tc->up_ctx);
        return NULL;
    }
    tc->up_storage = epoxy_gl_version() >= 42 || epoxy_has_gl_extension("GL_ARB_texture_storage");
    /* Its context stays for the process's life: NVIDIA keeps a driver
     * thread for every context that has existed, and won't make one again
     * sharing a context current on another thread (ticket 24). */
    while (!tc->stop) {
        if (!tc->upq) {
            pthread_cond_wait(&tc->up_work, &tc->lock);
            continue;
        }
        /* All that is queued (at most MAX_QUEUED), then one wait on the GPU
         * for the lot, rather than a round trip each. */
        entry *batch = tc->upq;
        tc->upq = NULL;
        pthread_mutex_unlock(&tc->lock);
        double t0 = bs_mono_ms();
        /* The batch's GPU span, for the bench's per-layer timing (ticket 42). */
        GLuint span_q[2] = {0, 0};
        if (bs_gfx_prof_spans_wanted()) {
            glGenQueries(2, span_q);
            glQueryCounter(span_q[0], GL_TIMESTAMP);
        }
        size_t n = 0;
        for (entry *e = batch; e; e = e->job_next, n++) {
            uint64_t u0 = bs_art_io_now();
            e->tex = (bs_texture){.id = gl_upload(tc, e), .w = e->pixels.w, .h = e->pixels.h};
            bs_art_io_add(e->io_slot, BS_ART_IO_UPLOAD, bs_art_io_now() - u0);
        }
        /* On the GPU before the loop may draw them. */
        uint64_t w0 = bs_art_io_now();
        if (span_q[0])
            glQueryCounter(span_q[1], GL_TIMESTAMP);
        up_wait_gpu();
        if (span_q[0]) {
            GLuint64 g0 = 0, g1 = 0;
            glGetQueryObjectui64v(span_q[0], GL_QUERY_RESULT, &g0);
            glGetQueryObjectui64v(span_q[1], GL_QUERY_RESULT, &g1);
            glDeleteQueries(2, span_q);
            bs_gfx_prof_upload_span(g0, g1, t0, bs_mono_ms());
        }
        uint64_t waited = (bs_art_io_now() - w0) / n; /* ticket 37: the batch's wait, shared out */
        for (entry *e = batch; e; e = e->job_next)
            bs_art_io_add(e->io_slot, BS_ART_IO_UPLOAD, waited);
        tc->up_head = 0;
        entry *last = batch;
        for (entry *e = batch; e; e = e->job_next) {
            bs_image_free(&e->pixels);
            last = e;
        }
        double took = bs_mono_ms() - t0;
        pthread_mutex_lock(&tc->lock);
        tc->thread_uploads += n;
        tc->batches++;
        tc->batch_ms_total += took;
        if (took > tc->batch_ms_max)
            tc->batch_ms_max = took;
        last->job_next = tc->results;
        tc->results = batch;
        __atomic_store_n(&tc->results_waiting, true, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&tc->lock);
        bs_ui_wake();
        pthread_mutex_lock(&tc->lock);
    }
    pthread_mutex_unlock(&tc->lock);
    if (tc->up_ring)
        glDeleteBuffers(1, &tc->up_ring); /* unmaps it */
    bs_upload_context_release(tc->up_ctx);
    return NULL;
}

/* A context sharing the current one, for the upload thread; false = none
 * (BIGSCREEN_UPLOAD_THREAD=0, or =1 / unset where it isn't the default;
 * upload_context_os.h: no surfaceless EGL contexts, not EGL, or WGL refused
 * it). */
static bool start_upload_thread(bs_textures *tc)
{
    const char *env = getenv("BIGSCREEN_UPLOAD_THREAD");
    if (env && *env ? strcmp(env, "0") == 0 : !bs_upload_thread_by_default())
        return false;
    tc->up_ctx = bs_upload_context_create();
    if (!tc->up_ctx)
        return false;
    tc->gl_thread = true;
    if (pthread_create(&tc->up_thread, NULL, upload_main, tc) != 0) {
        tc->gl_thread = false;
        bs_upload_context_destroy(tc->up_ctx);
        tc->up_ctx = NULL;
        return false;
    }
    /* Wait until its context is current (before any loader runs), so a
     * failure falls back to uploading on the loop thread cleanly. */
    pthread_mutex_lock(&tc->lock);
    while (tc->up_started == 0)
        pthread_cond_wait(&tc->up_work, &tc->lock);
    bool ok = tc->up_started > 0;
    pthread_mutex_unlock(&tc->lock);
    if (!ok) {
        pthread_join(tc->up_thread, NULL);
        tc->gl_thread = false;
        bs_upload_context_destroy(tc->up_ctx);
        tc->up_ctx = NULL;
        return false;
    }
    return true;
}

static int cmp_last_wanted(const void *a, const void *b)
{
    const entry *x = *(entry *const *)a, *y = *(entry *const *)b;
    return x->last_wanted < y->last_wanted ? -1 : x->last_wanted > y->last_wanted;
}

static size_t cap_bytes(const bs_textures *tc)
{
    return bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h, RESIDENT_CAP_MAX_FACTOR);
}

static bool over_cap(const bs_textures *tc)
{
    return tc->resident_bytes >
           bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h, RESIDENT_CAP_MAX_FACTOR);
}

static bool over_cap_with(const bs_textures *tc, size_t bytes)
{
    return tc->resident_bytes + bytes >
           bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h, RESIDENT_CAP_MAX_FACTOR);
}

static size_t decoded_cap(const bs_textures *tc)
{
    return bs_fit_scale_cap(DECODED_CAP_1080P, tc->fb_w, tc->fb_h, DECODED_CAP_MAX_FACTOR);
}

/* Prefetched art to drop first: asked for longest ago, then farthest in
 * the window (asked for last). */
static int cmp_farthest(const void *a, const void *b)
{
    const entry *x = *(entry *const *)a, *y = *(entry *const *)b;
    if (x->last_wanted != y->last_wanted)
        return x->last_wanted < y->last_wanted ? -1 : 1;
    return x->rank > y->rank ? -1 : x->rank < y->rank;
}

/* Drops the least recently wanted textures (not wanted this frame) while
 * over the cap. */
static void evict(bs_textures *tc)
{
    if (!over_cap(tc))
        return;
    bs_ptr_list old = {0};
    for (size_t i = 0; i < BUCKETS; i++)
        for (entry *e = tc->buckets[i]; e; e = e->next)
            if (e->state == E_READY && e->last_wanted + 1 < tc->frame && !e->pinned)
                bs_ptr_list_push(&old, e);
    if (old.count)
        qsort(old.items, old.count, sizeof *old.items, cmp_last_wanted);
    for (size_t i = 0; i < old.count && over_cap(tc); i++) {
        entry *e = old.items[i];
        drop_texture(tc, e, true);
        e->state = E_WANTED;
        e->gone = G_CAP;
        e->gone_frame = tc->frame;
        tc->evictions++;
    }
    bs_ptr_list_clear(&old, NULL);
    if (!tc->directed || !over_cap(tc))
        return;
    /* Still over (BIGSCREEN_EXP_PREFETCH): the window's prefetched art
     * that hasn't been on screen lately goes, farthest first, rather than
     * the window holding more than the cap. */
    for (size_t i = 0; i < BUCKETS; i++)
        for (entry *e = tc->buckets[i]; e; e = e->next)
            if (e->state == E_READY && e->drawn + tc->recent_frames < tc->frame + 1 && !e->pinned)
                bs_ptr_list_push(&old, e);
    if (old.count)
        qsort(old.items, old.count, sizeof *old.items, cmp_farthest);
    for (size_t i = 0; i < old.count && over_cap(tc); i++) {
        entry *e = old.items[i];
        drop_texture(tc, e, true);
        e->state = E_WANTED;
        e->gone = G_CAP;
        e->gone_frame = tc->frame;
        tc->evictions++;
        tc->evicted_soon++;
    }
    bs_ptr_list_clear(&old, NULL);
}

/* Least wanted first: not on screen lately, then wanted longest ago. */
static int cmp_least_wanted(const void *a, const void *b)
{
    const entry *x = *(entry *const *)a, *y = *(entry *const *)b;
    if (x->drawn != y->drawn)
        return x->drawn < y->drawn ? -1 : 1;
    return x->last_wanted < y->last_wanted ? -1 : x->last_wanted > y->last_wanted;
}

static void forget_decoded(bs_textures *tc, entry *e)
{
    if (e->state == E_UPLOADING) /* parked part way: its texture goes too */
        drop_texture(tc, e, true);
    free_pixels(tc, &e->pixels);
    tc->decoded_bytes -= e->bytes;
    e->state = E_WANTED;
    e->gone = G_STALE;
    e->gone_frame = tc->frame;
    tc->dropped++;
}

/* Decoded art nobody asked for lately goes back to "load when asked"
 * rather than spending the upload budget, and what waits is capped. */
static void prune_waiting(bs_textures *tc)
{
    size_t kept = 0;
    for (size_t i = 0; i < tc->waiting.count; i++) {
        entry *e = tc->waiting.items[i];
        if (e->pinned) {
            tc->waiting.items[kept++] = e; /* the covered screen's (ticket 41): only the cap below drops it */
        } else if (bs_fit_stale(tc->frame, e->last_wanted, STALE_FRAMES)) {
            forget_decoded(tc, e);
        } else if (tc->directed && bs_prefetch_drop_decoded(tc->frame, e->last_wanted, e->drawn >= e->queued_at)) {
            forget_decoded(tc, e); /* only prefetched, and out of the window */
            tc->dropped_soon++;
        } else {
            tc->waiting.items[kept++] = e;
        }
    }
    tc->waiting.count = kept;
    size_t cap = decoded_cap(tc);
    if (tc->decoded_bytes <= cap)
        return;
    qsort(tc->waiting.items, tc->waiting.count, sizeof *tc->waiting.items, cmp_least_wanted);
    size_t *bytes = bs_xcalloc(tc->waiting.count, sizeof *bytes);
    for (size_t i = 0; i < tc->waiting.count; i++)
        bytes[i] = ((entry *)tc->waiting.items[i])->bytes;
    size_t drop = bs_fit_over_cap(tc->decoded_bytes, cap, bytes, tc->waiting.count);
    free(bytes);
    for (size_t i = 0; i < drop; i++)
        forget_decoded(tc, tc->waiting.items[i]);
    memmove(tc->waiting.items, tc->waiting.items + drop, (tc->waiting.count - drop) * sizeof *tc->waiting.items);
    tc->waiting.count -= drop;
}

static void dispatch(bs_textures *tc, bs_ptr_list *list)
{
    for (size_t i = 0; i < list->count && tc->queued < MAX_QUEUED; i++) {
        entry *e = list->items[i];
        if (e->state != E_WANTED)
            continue;
        e->state = E_QUEUED;
        e->queued_at = tc->frame + 1;
        tc->queued++;
        pthread_mutex_lock(&tc->lock);
        /* In the order asked: visible first. */
        e->job_next = NULL;
        if (tc->jobs)
            tc->jobs_tail->job_next = e;
        else
            tc->jobs = e;
        tc->jobs_tail = e;
        pthread_cond_signal(&tc->work);
        pthread_mutex_unlock(&tc->lock);
    }
}

/* ---- Directed prefetch (BIGSCREEN_EXP_PREFETCH, ticket 31) ---------------------- */

/* A texture's bytes, on average so far. */
static size_t avg_bytes(const bs_textures *tc)
{
    return tc->resident ? tc->resident_bytes / tc->resident : AVG_BYTES_PRIOR;
}

/* A queued job's place: on screen first; with tiers near, then deep. */
static int job_key(const bs_textures *tc, const entry *e)
{
    if (!e->soon)
        return BS_TIER_VISIBLE;
    return tc->tiers ? e->tier : BS_TIER_DEEP;
}

static bool job_before(const bs_textures *tc, const entry *a, const entry *b)
{
    int ka = job_key(tc, a), kb = job_key(tc, b);
    return ka != kb ? ka < kb : ka != BS_TIER_VISIBLE && a->rank < b->rank;
}

/* Loads not started yet that no painter asked for this frame (out of the
 * window, or scrolled past) are cancelled: they go back to "load when
 * asked". The rest are put in order: on screen first, then prefetches as
 * asked (nearest first; with tiers near before deep). At most MAX_QUEUED jobs, under the lock. */
static void sort_jobs(bs_textures *tc)
{
    entry *keep[MAX_QUEUED * 2];
    int n = 0;
    pthread_mutex_lock(&tc->lock);
    for (entry *e = tc->jobs, *next; e; e = next) {
        next = e->job_next;
        if (e->last_wanted != tc->frame) {
            e->state = E_WANTED;
            e->soon = false;
            e->deep = false;
            tc->queued--;
            tc->cancelled++;
        } else if (n < (int)(sizeof keep / sizeof keep[0])) {
            if (e->soon && e->drawn == tc->frame + 1)
                e->soon = false; /* on screen now */
            e->deep = tc->tiers && job_key(tc, e) == BS_TIER_DEEP;
            keep[n++] = e;
        }
    }
    /* Stable: on screen first, then prefetches by rank. */
    for (int i = 1; i < n; i++) {
        entry *e = keep[i];
        int j = i;
        while (j > 0 && job_before(tc, e, keep[j - 1])) {
            keep[j] = keep[j - 1];
            j--;
        }
        keep[j] = e;
    }
    tc->jobs = n ? keep[0] : NULL;
    tc->jobs_tail = n ? keep[n - 1] : NULL;
    for (int i = 0; i < n; i++)
        keep[i]->job_next = i + 1 < n ? keep[i + 1] : NULL;
    pthread_mutex_unlock(&tc->lock);
}

/* Queues one load: on screen ahead of every prefetch not started yet. */
static void enqueue(bs_textures *tc, entry *e, bool soon)
{
    e->state = E_QUEUED;
    e->soon = soon;
    e->queued_at = tc->frame + 1;
    e->job_next = NULL;
    tc->queued++;
    pthread_mutex_lock(&tc->lock);
    e->deep = tc->tiers && job_key(tc, e) == BS_TIER_DEEP;
    if (tc->tiers) {
        /* After every job that goes before it (the list is in order). */
        entry *at = NULL;
        for (entry *j = tc->jobs; j && !job_before(tc, e, j); j = j->job_next)
            at = j;
        e->job_next = at ? at->job_next : tc->jobs;
        if (at)
            at->job_next = e;
        else
            tc->jobs = e;
        if (!e->job_next)
            tc->jobs_tail = e;
    } else if (!soon && tc->jobs && tc->jobs->soon) {
        e->job_next = tc->jobs;
        tc->jobs = e;
    } else if (!soon) {
        entry *at = tc->jobs;
        while (at && at->job_next && !at->job_next->soon)
            at = at->job_next;
        if (!at) {
            tc->jobs = tc->jobs_tail = e;
        } else {
            e->job_next = at->job_next;
            at->job_next = e;
            if (!e->job_next)
                tc->jobs_tail = e;
        }
    } else {
        if (tc->jobs)
            tc->jobs_tail->job_next = e;
        else
            tc->jobs = e;
        tc->jobs_tail = e;
    }
    pthread_cond_signal(&tc->work);
    pthread_mutex_unlock(&tc->lock);
}

/* Evicts textures nobody wanted in the last RECENT_FRAMES, least lately
 * wanted first, until `need` bytes are free or none are left. */
static bool make_room(bs_textures *tc, size_t need)
{
    bs_ptr_list old = {0};
    for (size_t i = 0; i < BUCKETS; i++)
        for (entry *e = tc->buckets[i]; e; e = e->next)
            if (e->state == E_READY && e->last_wanted + tc->recent_frames < tc->frame && !e->pinned)
                bs_ptr_list_push(&old, e);
    if (old.count)
        qsort(old.items, old.count, sizeof *old.items, cmp_last_wanted);
    size_t freed = 0;
    for (size_t i = 0; i < old.count && freed < need; i++) {
        entry *e = old.items[i];
        freed += e->bytes;
        drop_texture(tc, e, true);
        e->state = E_WANTED;
        e->gone = G_ROOM;
        e->gone_frame = tc->frame;
        tc->evictions++;
    }
    bs_ptr_list_clear(&old, NULL);
    return freed > 0;
}

/* Bytes the prefetches may bring in this frame without pushing art out
 * of the caps: the resident cap less what is resident, decoded and
 * loading (first evicting, a batch at a time, what nobody wanted in the
 * last RECENT_FRAMES, so art wanted lately stays and the cap holds), and
 * half the decoded cap, the other half kept for visible art. */
static size_t prefetch_room(bs_textures *tc)
{
    size_t avg = avg_bytes(tc);
    size_t cap = bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h, RESIDENT_CAP_MAX_FACTOR);
    size_t used = tc->resident_bytes + tc->decoded_bytes + (size_t)tc->queued * avg;
    if (used + avg > cap && tc->frame >= tc->room_next) {
        /* Eviction can't make room for decoded art piling up, only old textures. */
        size_t res = tc->resident_bytes + (size_t)tc->queued * avg;
        if (res + ROOM_BATCH * avg > cap && !make_room(tc, res + ROOM_BATCH * avg - cap))
            tc->room_next = tc->frame + ROOM_RETRY_FRAMES; /* nothing old: don't look again for a while */
        used = tc->resident_bytes + tc->decoded_bytes + (size_t)tc->queued * avg;
    }
    size_t room = used < cap ? cap - used : 0;
    size_t half = decoded_cap(tc) / 2;
    size_t decoded = tc->decoded_bytes + (tc->gl_thread ? 0 : (size_t)tc->queued * avg);
    size_t droom = decoded < half ? half - decoded : 0;
    return room < droom ? room : droom;
}

/* Tiers: queued deep prefetches not started yet are taken back, the
 * farthest first, until the visible and near loads not queued yet fit. */
static void preempt_deep(bs_textures *tc)
{
    int wanted = 0;
    for (size_t i = 0; i < tc->want_now.count; i++)
        wanted += ((entry *)tc->want_now.items[i])->state == E_WANTED;
    for (size_t i = 0; i < tc->want_near.count; i++)
        wanted += ((entry *)tc->want_near.items[i])->state == E_WANTED;
    if (!wanted)
        return;
    pthread_mutex_lock(&tc->lock);
    int deep = 0;
    for (entry *e = tc->jobs; e; e = e->job_next)
        deep += e->deep;
    int n = bs_prefetch_preempt(tc->queued, MAX_QUEUED, wanted, deep);
    /* The list is in order, deep last: take n from its end. */
    for (; n > 0; n--) {
        entry *prev = NULL, *e = tc->jobs;
        while (e && e->job_next) {
            prev = e;
            e = e->job_next;
        }
        if (!e || !e->deep)
            break;
        if (prev)
            prev->job_next = NULL;
        else
            tc->jobs = NULL;
        tc->jobs_tail = prev;
        e->state = E_WANTED;
        e->soon = e->deep = false;
        tc->queued--;
        tc->preempted++;
    }
    pthread_mutex_unlock(&tc->lock);
}

/* This frame's loads: on screen first, then prefetches (in the order the
 * painters asked, nearest first) while a loader slot stays free for
 * visible art and the caps have room. */
static void dispatch_directed(bs_textures *tc)
{
    sort_jobs(tc);
    if (tc->tiers)
        preempt_deep(tc);
    for (size_t i = 0; i < tc->want_now.count && tc->queued < MAX_QUEUED; i++) {
        entry *e = tc->want_now.items[i];
        if (e->state == E_WANTED)
            enqueue(tc, e, false);
    }
    /* Tiers: art about to scroll in loads next, even while art on screen
     * waits (it will be on screen in a frame or two). */
    for (size_t i = 0; tc->tiers && i < tc->want_near.count && tc->queued < MAX_QUEUED; i++) {
        entry *e = tc->want_near.items[i];
        if (e->state == E_WANTED)
            enqueue(tc, e, true);
    }
    /* Spare capacity only: none while art on screen still waits. */
    if (!tc->deep || !tc->want_soon.count || tc->queued >= SOON_SLOTS || tc->shown_waiting)
        return;
    size_t room = prefetch_room(tc), avg = avg_bytes(tc);
    size_t i = 0;
    for (; i < tc->want_soon.count && tc->queued < SOON_SLOTS && room >= avg; i++) {
        entry *e = tc->want_soon.items[i];
        if (e->state != E_WANTED)
            continue;
        enqueue(tc, e, true);
        room -= avg;
    }
    for (; i < tc->want_soon.count; i++)
        if (((entry *)tc->want_soon.items[i])->state == E_WANTED && room < avg) {
            tc->soon_held++;
            break;
        }
}

/* Fitted to a framebuffer smaller than the current one (its load started
 * before the framebuffer grew), so too small to keep (UR-5). */
static bool fitted_too_small(const bs_textures *tc, const entry *e, int w)
{
    if (!tc->fit || !e->reduced || !tc->fb_w)
        return false;
    int min_w, min_h;
    bs_fit_min_size(e->fit, e->stored_w, e->stored_h, tc->fb_w, tc->fb_h, &min_w, &min_h);
    return min_w > w;
}

/* Finished loads, and (without the upload thread) this frame's uploads. */
static void take_loads(bs_textures *tc, double now_ms, double budget_ms, int kind)
{
    double t0 = bs_mono_ms();
    tc->now_ms = now_ms;
    pthread_mutex_lock(&tc->lock);
    entry *done = tc->results;
    tc->results = NULL;
    __atomic_store_n(&tc->results_waiting, false, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&tc->lock);
    for (entry *e = done, *next; e; e = next) {
        next = e->job_next;
        tc->queued--;
        bool small = (e->tex.id || e->pixels.px) && fitted_too_small(tc, e, e->tex.id ? e->tex.w : e->pixels.w);
        if (e->tex.id) { /* uploaded on the upload thread */
            e->bytes = bs_fit_texture_bytes(e->tex.w, e->tex.h, e->mips);
            tc->resident++;
            tc->resident_bytes += e->bytes;
            if (small) {
                drop_texture(tc, e, true);
            } else {
                became_ready(tc, e, now_ms);
                if (tc->resident_bytes > tc->resident_peak)
                    tc->resident_peak = tc->resident_bytes;
            }
        } else if (e->pixels.px && small) {
            free_pixels(tc, &e->pixels);
        } else if (e->pixels.px) {
            e->state = E_DECODED;
            bs_ptr_list_push(&tc->waiting, e);
            tc->decoded_bytes += e->bytes;
            if (tc->decoded_bytes > tc->decoded_peak)
                tc->decoded_peak = tc->decoded_bytes;
        } else {
            e->state = e->recheck ? E_WANTED : E_MISSING;
            tc->missing += !e->recheck && !e->bad;
            tc->bad_files += !e->recheck && e->bad;
            e->asked_ms = 0;
        }
        if (small) { /* loads again at the current size, as set_framebuffer's */
            e->state = E_WANTED;
            e->gone = G_FB;
            e->gone_frame = tc->frame;
        }
        e->recheck = false;
    }
    if (tc->waiting.count)
        prune_waiting(tc);
    if (tc->gl_thread)
        return;
    bool work = done || tc->frame_count || tc->cur || tc->waiting.count;
    size_t makes = tc->makes;
    if (done)
        stat_add(&tc->steps[S_HANDOFF], bs_mono_ms() - t0);
    loop_uploads(tc, t0, now_ms, budget_ms);
    if (work) {
        double took = bs_mono_ms() - t0;
        stat_add(&tc->frames_by[kind], took);
        if (kind == F_ANIM && took > tc->upload_max[0])
            tc->upload_max[0] = took;
        if (took > tc->upload_max[1])
            tc->upload_max[1] = took;
        if (tc->frame < tc->return_until) { /* ticket 41: the frames after playback */
            if (took > tc->return_frame_max_ms)
                tc->return_frame_max_ms = took;
            if (took > tc->return_frame_worst_ms)
                tc->return_frame_worst_ms = took;
        }
        if (took > budget_ms + 0.5) {
            tc->over_by[kind]++;
            tc->over_make[kind] += tc->makes != makes;
            if (took - budget_ms > tc->over_max[kind])
                tc->over_max[kind] = took - budget_ms;
        }
    }
}

void bs_textures_begin_frame(bs_textures *tc, double now_ms, double budget_ms)
{
    if (!tc->warmed) /* the first frame: no art loaded yet */
        warm_up_storage(tc);
    take_loads(tc, now_ms, budget_ms, budget_ms < BS_UPLOAD_BUDGET_IDLE_MS ? F_ANIM : F_IDLE);
    tc->ready_shown = 0;
    tc->return_frames += tc->frame < tc->return_until;
}

bool bs_textures_pump(bs_textures *tc, double now_ms, double budget_ms)
{
    take_loads(tc, now_ms, budget_ms, F_PUMP);
    glFlush(); /* no swap follows: start the copies now */
    bool shown = tc->ready_shown > 0;
    tc->ready_shown = 0;
    return shown;
}

bool bs_textures_pumping(const bs_textures *tc) { return tc->pump; }

void bs_textures_set_framebuffer(bs_textures *tc, int fb_w, int fb_h)
{
    if (fb_w == tc->fb_w && fb_h == tc->fb_h)
        return;
    bool directed = bs_prefetch_directed(tc->prefetch_env, fb_w, fb_h);
    if (directed != tc->directed || !tc->fb_w)
        BS_LOG_I("ui", "art prefetch at %dx%d: %s%s", fb_w, fb_h,
                 directed ? "direction-aware" : "a fixed margin either side",
                 tc->prefetch_env >= 0 ? " (BIGSCREEN_EXP_PREFETCH)" : "");
    tc->directed = directed;
    bool first = !tc->fb_w;
    tc->fb_w = fb_w;
    tc->fb_h = fb_h;
    pthread_mutex_lock(&tc->lock);
    tc->load_fb_w = fb_w;
    tc->load_fb_h = fb_h;
    pthread_mutex_unlock(&tc->lock);
    if (first || !tc->fit)
        return;
    /* Bigger than before: art fitted to the old size loads again. */
    size_t dropped = 0;
    for (size_t i = 0; i < BUCKETS; i++) {
        for (entry *e = tc->buckets[i]; e; e = e->next) {
            /* The state first: a loader writes `reduced` while E_QUEUED (UR-12). */
            if ((e->state != E_READY && e->state != E_DECODED) || !e->reduced)
                continue;
            int w = e->state == E_READY ? e->tex.w : e->pixels.w, min_w, min_h;
            bs_fit_min_size(e->fit, e->stored_w, e->stored_h, fb_w, fb_h, &min_w, &min_h);
            if (min_w <= w)
                continue;
            if (e->state == E_READY) {
                drop_texture(tc, e, true);
                e->state = E_WANTED;
            } else {
                for (size_t j = 0; j < tc->waiting.count; j++)
                    if (tc->waiting.items[j] == e)
                        tc->waiting.items[j] = tc->waiting.items[--tc->waiting.count];
                forget_decoded(tc, e);
            }
            e->gone = G_FB;
            e->gone_frame = tc->frame;
            dropped++;
        }
    }
    if (dropped)
        BS_LOG_I("ui", "framebuffer now %dx%d: %zu art textures load again at the bigger size", fb_w, fb_h, dropped);
}

/* Ticket 39: storage of a backdrop's size (one level), made now and put
 * in the pool, where the next upload of that size takes it. Made even
 * with one of that size pooled already: it is also the driver's first
 * allocation since playback (a mode switch back, mpv's video freed),
 * which may cost what the session's very first did (warm_up_storage),
 * and that cost belongs here rather than on a frame. ms, or -1 if it
 * can't be (the upload thread makes its own storage). */
static double make_return_storage(bs_textures *tc, int w, int h)
{
    if (tc->gl_thread || !tc->storage || w <= 0 || h <= 0)
        return -1;
    double t0 = bs_mono_ms();
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); /* the pixel below is client memory */
    glBindTexture(GL_TEXTURE_2D, id);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    /* One pixel in, so a driver that allocates lazily does it now. The
     * upload that takes it overwrites every row, and it is drawn only once
     * that upload's fence has signalled, as any pooled texture. */
    static const uint8_t px[4] = {0, 0, 0, 255};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindTexture(GL_TEXTURE_2D, 0);
    double took = bs_mono_ms() - t0;
    if (!pool_put(tc, (bs_texture){.id = id, .w = w, .h = h}, 1))
        glDeleteTextures(1, &id);
    return took;
}

double bs_textures_cover(bs_textures *tc, bool covered)
{
    if (covered == tc->covered)
        return 0;
    double t0 = bs_mono_ms();
    tc->covered = covered;
    if (covered) {
        /* What the last frame showed: the screen beneath. */
        tc->covered_ms = t0;
        size_t ready = 0, bytes = 0;
        for (size_t i = 0; i < BUCKETS; i++)
            for (entry *e = tc->buckets[i]; e; e = e->next)
                if (e->drawn && e->drawn == tc->frame) {
                    e->pinned = tc->pin_covered;
                    bs_ptr_list_push(&tc->pinned, e);
                    ready += e->state == E_READY;
                    bytes += e->state == E_READY ? e->bytes : 0;
                }
        BS_LOG_I("ui", "playback screen up: the screen beneath showed %zu art textures (%zu on the GPU, %.1f MB), %s",
                 tc->pinned.count, ready, (double)bytes / MIB,
                 tc->pin_covered ? "kept across playback" : "evictable (BIGSCREEN_EXP_PIN_COVERED=0)");
        return 0;
    }
    /* Back: unpinned (the page asks for them again in its first frame),
     * and storage the next backdrop will need, made before that frame. */
    size_t kept = 0;
    int bw = 0, bh = 0;
    for (size_t i = 0; i < tc->pinned.count; i++) {
        entry *e = tc->pinned.items[i];
        e->pinned = false;
        kept += e->state == E_READY;
        if (e->state == E_READY && e->variant == BS_ART_BACKDROP && !e->mips && e->tex.w * e->tex.h > bw * bh)
            bw = e->tex.w, bh = e->tex.h;
    }
    size_t shown = tc->pinned.count;
    bs_ptr_list_clear(&tc->pinned, NULL);
    tc->returns++;
    tc->return_until = tc->frame + RETURN_FRAMES;
    if (!bw)
        bw = tc->fb_w, bh = tc->fb_h;
    double made = tc->return_storage ? make_return_storage(tc, bw, bh) : -1;
    if (made > tc->return_storage_max_ms)
        tc->return_storage_max_ms = made;
    char storage[96];
    if (made >= 0)
        snprintf(storage, sizeof storage, "storage for a %dx%d backdrop made and pooled in %.2f ms", bw, bh, made);
    else
        snprintf(storage, sizeof storage, "%s", !tc->return_storage ? "no storage made (BIGSCREEN_EXP_RETURN_STORAGE=0)"
                                              : tc->gl_thread         ? "storage made on the upload thread"
                                                                      : "no storage made (no texture storage)");
    BS_LOG_I("ui", "playback screen gone after %.1f s: %zu of the %zu art textures the screen beneath showed still on "
                   "the GPU; %s before the first frame back",
             (t0 - tc->covered_ms) / 1000.0, kept, shown, storage);
    return bs_mono_ms() - t0;
}

void bs_textures_end_frame(bs_textures *tc)
{
    /* The loads asked for while drawing, visible ones first; prefetches
     * wait while decoded art piles up. */
    if (tc->directed) {
        dispatch_directed(tc);
    } else {
        dispatch(tc, &tc->want_now);
        if (tc->decoded_bytes < decoded_cap(tc))
            dispatch(tc, &tc->want_soon);
    }
    tc->asks = 0;
    tc->shown_waiting = 0;
    bs_ptr_list_clear(&tc->want_now, NULL);
    bs_ptr_list_clear(&tc->want_soon, NULL);
    bs_ptr_list_clear(&tc->want_near, NULL);
    evict(tc);
    tc->frame++;
}

bool bs_textures_uploads_pending(bs_textures *tc)
{
    return tc->waiting.count || tc->cur || tc->frame_count ||
           __atomic_load_n(&tc->results_waiting, __ATOMIC_ACQUIRE);
}
