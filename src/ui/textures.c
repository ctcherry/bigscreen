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
#include "platform/switches.h"
#include "ui/gfx.h"
#include "ui/mono.h"
#include "ui/prefetch_rules.h"
#include "ui/renderer.h"
#include "ui/texture_rules.h"
#include "ui/texture_load.h"
#include "ui/texture_sched.h"
#include "ui/textures_stats.h"
#include "ui/ui.h"
#include "ui/upload_context_os.h"

#define BUCKETS 8192
#define LOADERS 2
#define POOL 16      /* dropped textures kept for reuse by the next of the same size and levels */
/* ... and their bytes, at most, at 1080p; 4x that at 4K. Outside the
 * resident cap (UR-16): 16 backdrops would be 133 MB over it at 1080p. */
#define POOL_CAP_1080P (24u << 20)
#define POOL_CAP_MAX_FACTOR 4.0
/* Decoded art waiting for upload, at most (bytes) at 1080p; 4x that at 4K,
 * where the art isn't fitted smaller. */
#define DECODED_CAP_1080P (48u << 20)
#define DECODED_CAP_MAX_FACTOR 4.0
#define RESIDENT_CAP_MAX_FACTOR 2.0 /* BS_TEXTURES_MAX_MB at 1080p, twice that at 4K */
#define UP_RING_BYTES (32u << 20) /* the upload thread's staging buffer */
#define HURRY_EVERY_MS 1000.0 /* a missing texture on screen asks the Artwork Pipeline again after this */
/* Uploads on the loop thread (no upload thread): */
#define CHUNK_BYTES (256 * 1024) /* rows of one mip level staged and uploaded at a time, at most */
#define RING_BYTES (16u << 20)   /* the staging pixel buffer, reused as frames' fences signal */
#define RING_ALIGN 256
#define FRAMES 8                 /* frames whose uploads may be on the GPU at once */
#define MIB (1024.0 * 1024.0)
#define GPU_MS_PER_MIB_PRIOR 0.5 /* until GL timestamps have measured it */
#define CPU_MS_PER_MIB_PRIOR 0.5 /* a chunk's staging and copy call, until measured */
#define MAKE_MS_PRIOR 0.5        /* new storage, until measured */
#define MAKE_RECENT 8            /* new storage times whose median decides a later step's */
#define FIRST_MS_PRIOR 0.1       /* a first chunk's extra, until measured */
/* Every single step fits the budget, not only the frame's sum: */
#define CHUNK_MIN_BYTES (32 * 1024)
#define CHUNK_TARGET_MS 0.5 /* a chunk's CPU plus GPU time, at most (or a quarter of the budget) */
#define RETIRE_MAX 2        /* upload frames retired a call */
/* BIGSCREEN_EXP_PREFETCH (ticket 31): */
#define AVG_BYTES_PRIOR (512u << 10) /* a texture's bytes, until some are resident */
#define ROOM_RETRY_FRAMES 15 /* after finding nothing old to evict, frames before looking again */
/* BIGSCREEN_EXP_PREFETCH unset: direction-aware up to about 1080p's
 * pixels, a fixed margin above (bs_prefetch_directed). Measured (ticket
 * 31): at 1080p it halves the cards drawn without art in a fast scroll;
 * at 4K, where uploads can't keep up and the resident cap holds fewer
 * rows, it lengthened some waits. */

typedef enum entry_state {
    E_WANTED,  /* not loaded; load when asked for */
    E_QUEUED,  /* with a loader */
    E_DECODED, /* pixels waiting for upload */
    E_UPLOADING, /* loop thread: its storage made, chunks going up; drawn once its fence signals */
    E_READY,   /* on the GPU */
    E_MISSING, /* no file (yet), or a bad one (`bad`); waits for art_ready */
} entry_state;

typedef struct entry {
    /* What the scheduling rules see (texture_sched.h): last_wanted, drawn,
     * queued_at, rank, bytes (pixels held while decoded, the texture's
     * bytes while resident), soon (queued as a prefetch), pinned (shown by
     * the screen the playback screen covers, ticket 41). First, so the
     * cache's lists of entries are lists of items. The loop thread's
     * alone, in every state. */
    bs_texsched_item item;
    /* Written once by the loop in find(), before any other thread can
     * reach the entry; read-only after (a loader reads them while it holds
     * the entry). */
    char *handle;
    bs_art_variant variant;
    entry_state state; /* the loop thread's only */
    /* The image on its way to the GPU (texture_load.h): its holder's alone.
     * While E_QUEUED a loader, then the upload thread if there is one, hold
     * it and the loop does not touch it; in every other state the loop. */
    bs_texture_load load;
    uint64_t listed_now;    /* frame number + 1 it went on want_now; 0 = never */
    uint64_t listed_soon;   /* frame number + 1 it went on want_soon; 0 = never */
    bool recheck;           /* art_ready came while queued: a miss isn't final */
    bool bad;               /* its last load found a file that won't read or decode: logged once, never hurried */
    double hurried_ms;      /* monotonic ms it last asked the pipeline to hurry; 0 = never */
    struct entry *next;     /* bucket chain */
    struct entry *job_next; /* the jobs and results lists: under tc->lock while on one, else the loop's */
    double asked_ms;        /* a painter first asked for it to draw and it wasn't ready; 0 = not waiting */
    bool card;              /* asked_ms is a card's (bs_textures_get_card) */
    unsigned char gone;     /* why it last left the GPU or its decoded pixels went (gone_kind) */
    uint64_t gone_frame;    /* the frame that happened in */
} entry;
_Static_assert(offsetof(entry, item) == 0, "an entry's list is a list of its items (texture_sched.h)");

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
    bool fit;   /* art decoded at the size it is drawn (BIGSCREEN_ART_FIT=0: full size); set before the
                 * loaders start, never changed while they run */
    int fb_w, fb_h;           /* the framebuffer art is fitted to (loop) */
    int load_fb_w, load_fb_h; /* the same, for the loaders (under tc->lock) */
    double now_ms;            /* this frame's */
    size_t decoded_bytes;     /* pixels waiting for their upload (E_DECODED, and cur) */
    size_t ready_shown;       /* became ready while on screen, since the last frame or pump */
    bool pump_blocked;        /* the last pump could do nothing; cleared by a frame (bs_fit_pump_blocked) */
    bs_textures_stats *stats;  /* for the exit log and --bench (textures_stats.h) */
    bool directed;                /* direction-aware prefetch, now */
    int prefetch_env;             /* BIGSCREEN_EXP_PREFETCH: 1 on, 0 off, -1 unset (by framebuffer) */
    unsigned asks;                /* asked for so far this frame (an entry's rank) */
    uint64_t room_next;           /* the frame make_room may look again */
    unsigned shown_waiting;       /* drawn this frame without its art (a file to load): prefetches wait */
    double cpu_ms_per_mib;        /* a chunk's CPU time, measured */
    double make_ms;               /* new storage, measured */
    double make_recent[MAKE_RECENT]; /* the last new storage times, for the later-step estimate */
    size_t make_recent_n;
    double first_ms;              /* a texture's first chunk beyond the others, measured */
    uint64_t made_frame;          /* frame number + 1 new storage was last made */
    bs_ptr_list trash;            /* pixels for the loaders to free (under the lock) */
    /* Asked for this frame and not loaded: visible first, then nearby. */
    bs_ptr_list want_now, want_soon;
    /* The scheduling rules' scratch (texture_sched.h), grown when needed
     * and kept: no allocation per frame. */
    bs_ptr_list resident_list; /* E_READY entries, for evict and make_room */
    size_t *order;             /* indices the rules write */
    bs_texsched_prune *verdicts;
    size_t scratch_n;          /* order and verdicts hold this many */
    int queued;     /* E_QUEUED count */
    bs_texture pool[POOL]; /* dropped, storage kept (allocating it is ~0.3-1 ms) */
    int pool_levels[POOL];
    /* With the upload thread: a fence the loop's context set when it pooled
     * the texture, so the upload thread's context doesn't overwrite it
     * while a frame that drew it may still be on the GPU. */
    GLsync pool_fence[POOL];
    int pool_count;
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
     * loop uploads under the frame budget as before. gl_thread is set
     * before the loaders start and never changed while they run. */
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
    bool ring_early;      /* the first begin_frame has made the staging ring (loop uploads) */
    struct up_frame {
        GLsync fence;     /* after the frame's chunks */
        GLuint q[2];      /* GL timestamps around them */
        size_t bytes;     /* pixels uploaded */
        size_t ring_bytes; /* ring space used, padding included */
        entry *done;      /* textures whose last chunk went in this frame */
    } frames[FRAMES];
    int frame_first, frame_count;
    double gpu_ms_per_mib; /* the uploads' GPU time, measured */
    /* Ticket 41, across playback: the art the covered screen showed stays,
     * storage for the return is made before the page's first frame, and
     * the first frames back are watched (textures_stats.c). */
    bool covered;
    double covered_ms;           /* monotonic ms the playback screen came up */
    bs_ptr_list pinned;
    /* Ticket 57: storage for the first poster and landscape card, made
     * after the first frame, and whether each kind's first upload has been
     * logged. */
    bool first_made;
    GLuint first_ids[2]; /* pooled until an upload takes them */
    bool first_logged[2];
};

static unsigned hash(const char *handle, bs_art_variant v)
{
    unsigned h = 2166136261u ^ (unsigned)v;
    for (const unsigned char *p = (const unsigned char *)handle; *p; p++)
        h = (h ^ *p) * 16777619u;
    return h % BUCKETS;
}

static entry *find(bs_textures *tc, const char *handle, bs_art_variant v, bool create)
{
    entry **b = &tc->buckets[hash(handle, v)];
    for (entry *e = *b; e; e = e->next)
        if (e->variant == v && strcmp(e->handle, handle) == 0)
            return e;
    if (!create)
        return NULL;
    entry *e = bs_xcalloc(1, sizeof *e);
    e->handle = bs_xstrdup(handle);
    e->variant = v;
    e->state = E_WANTED;
    e->load.io_slot = -1;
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

static bs_fit_kind fit_kind(bs_art_variant v)
{
    return v == BS_ART_BACKDROP ? BS_FIT_BACKDROP : v == BS_ART_LOGO ? BS_FIT_LOGO : BS_FIT_CARD;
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
        entry *e = tc->jobs; /* the first job */
        if (!e) {
            pthread_cond_wait(&tc->work, &tc->lock);
            continue;
        }
        tc->jobs = e->job_next;
        if (tc->jobs_tail == e)
            tc->jobs_tail = NULL;
        char key[BS_ART_KEY_MAX];
        bs_art_key(e->handle, key);
        fit_ctx fit = {.kind = fit_kind(e->variant), .on = tc->fit, .fb_w = tc->load_fb_w, .fb_h = tc->load_fb_h};
        pthread_mutex_unlock(&tc->lock);
        /* Only the loader touches e->load.pixels while E_QUEUED. JPEGs come
         * straight out as RGBA, at the size they are drawn. */
        char *error = NULL;
        uint64_t ns[BS_ART_IO_STAGES] = {0}; /* ticket 37: each step timed */
        bs_image_want want = {.fit = fit_size, .ctx = &fit, .rgba = true, .ns = ns};
        unsigned char *bytes = NULL;
        size_t len = 0;
        /* The store's lookup and read are timed as open and read (ticket 37b). */
        int got = bs_art_store_get(tc->store, reader, key, e->variant, &bytes, &len, ns);
        bool loaded = got == 0 && bs_image_decode_as(bytes, len, &want, &e->load.pixels, &error);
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
            e->load.pixels = (bs_image){0};
        } else if (e->load.pixels.channels == 3) {
            uint64_t t0 = bs_art_io_now();
            expand_rgba(&e->load.pixels);
            ns[BS_ART_IO_OTHER] += bs_art_io_now() - t0;
        }
        e->load.levels = 0;
        e->load.io_slot = -1;
        if (e->load.pixels.px) {
            e->load.stored_w = fit.w ? fit.w : e->load.pixels.w; /* PNG and WebP: never fitted */
            e->load.stored_h = fit.h ? fit.h : e->load.pixels.h;
            e->load.reduced = e->load.pixels.w < e->load.stored_w;
            e->load.mips = bs_fit_needs_mips(fit.kind, e->load.stored_w);
            /* The loop uploads the mip levels too, rather than
             * glGenerateMipmap in its frame (gl_thread never changes while
             * loaders run); the upload thread has the GPU make them. */
            uint64_t t0 = bs_art_io_now();
            e->load.levels = !e->load.mips ? 1 : !tc->gl_thread ? bs_image_add_mips(&e->load.pixels) : 0;
            ns[BS_ART_IO_OTHER] += bs_art_io_now() - t0;
            e->load.bytes = bs_image_mip_offset(e->load.pixels.w, e->load.pixels.h, e->load.levels > 0 ? e->load.levels : 1);
            /* Loaded art only (a missing file is a placeholder, not art). */
            e->load.io_slot = bs_art_io_begin(io_kind(e->variant, e->load.stored_w, e->load.stored_h));
            for (int st = BS_ART_IO_OPEN; st <= BS_ART_IO_OTHER; st++)
                bs_art_io_add(e->load.io_slot, (bs_art_io_stage)st, ns[st]);
        }
        free(error);
        pthread_mutex_lock(&tc->lock);
        if (tc->gl_thread && e->load.pixels.px) {
            e->job_next = tc->upq;
            tc->upq = e;
            pthread_cond_signal(&tc->up_work);
            continue;
        }
        e->job_next = tc->results;
        tc->results = e;
        __atomic_store_n(&tc->results_waiting, true, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&tc->lock);
        bs_ui_wake(BS_WAKE_LOADER);
        pthread_mutex_lock(&tc->lock);
    }
    pthread_mutex_unlock(&tc->lock);
    bs_art_store_reader_close(reader);
    return NULL;
}

static bool start_upload_thread(bs_textures *tc);

bs_textures *bs_textures_create(const char *art_dir, bs_art_store *store)
{
    bs_textures *tc = bs_xcalloc(1, sizeof *tc);
    tc->fit = bs_switch_on("BIGSCREEN_ART_FIT");
    tc->prefetch_env = bs_switch_auto("BIGSCREEN_EXP_PREFETCH");
    tc->cpu_ms_per_mib = CPU_MS_PER_MIB_PRIOR;
    tc->make_ms = MAKE_MS_PRIOR;
    tc->first_ms = FIRST_MS_PRIOR;
    if (!tc->fit)
        BS_LOG_I("ui", "art at full size (BIGSCREEN_ART_FIT=0)");
    tc->stats = bs_textures_stats_create();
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

/* It is on the GPU from now: drawn from the next frame. */
static void became_ready(bs_textures *tc, entry *e, double now_ms)
{
    e->state = E_READY;
    e->load.tex.ready_ms = now_ms;
    if (e->item.drawn == tc->frame) { /* on screen in the last frame */
        tc->ready_shown++;
        bs_textures_stats_ready(tc->stats, e->asked_ms > 0, now_ms - e->asked_ms, e->card);
    }
    e->asked_ms = 0;
    e->card = false;
}

/* New storage made on the loop for e (ticket 41): logged when slow or in
 * the frames after playback, with what it was for and why it wasn't
 * resident. */
static void note_make(bs_textures *tc, const entry *e, double took)
{
    bs_textures_stats_made_for(tc->stats, &(bs_textures_made){.ms = took,
                                                              .what = variant_names[e->variant],
                                                              .w = e->load.pixels.w,
                                                              .h = e->load.pixels.h,
                                                              .mips = e->load.levels > 1,
                                                              .why_gone = gone_names[e->gone],
                                                              .was_resident = e->gone != G_NEVER,
                                                              .gone_frames = tc->frame - e->gone_frame,
                                                              .frame = tc->frame});
}

/* The resident cap (bytes). */
static size_t cap_bytes(const bs_textures *tc)
{
    return bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h, RESIDENT_CAP_MAX_FACTOR);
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

/* Into the pool for the next texture of its size and levels. A full pool
 * (by count or bytes) drops its oldest, so it keeps the sizes in use
 * (ticket 31); false only for a texture over the pool's whole cap: the
 * caller deletes it. */
static bool pool_put(bs_textures *tc, bs_texture tex, int levels)
{
    size_t bytes = bs_fit_texture_bytes(tex.w, tex.h, levels > 1);
    if (tc->gl_thread)
        pthread_mutex_lock(&tc->lock);
    bool fits = bytes <= pool_cap(tc); /* in an empty pool: else the pool isn't emptied for it */
    while (fits && tc->pool_count && (tc->pool_count == POOL || pool_over_with(tc, bytes))) {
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
    if (e->load.tex.id) {
        bool pooled = keep && pool_put(tc, e->load.tex, e->load.mips ? bs_image_mip_levels(e->load.tex.w, e->load.tex.h) : 1);
        if (!pooled) {
            GLuint id = e->load.tex.id;
            glDeleteTextures(1, &id);
        }
        tc->resident--;
        tc->resident_bytes -= e->item.bytes;
    }
    e->load.tex = (bs_texture){0};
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
    bs_textures_stats_log_exit(tc->stats, &(bs_textures_stats_log){.directed = tc->directed,
                                                                    .cap_mb = (int)(cap_bytes(tc) >> 20),
                                                                    .gpu_ms_per_mib = tc->gpu_ms_per_mib,
                                                                    .cpu_ms_per_mib = tc->cpu_ms_per_mib});
    bs_ptr_list_clear(&tc->pinned, NULL);
    bs_art_io_log(); /* ticket 37: the art's time by stage, the pipeline's checks included */
    for (size_t i = 0; i < BUCKETS; i++) {
        for (entry *e = tc->buckets[i], *next; e; e = next) {
            next = e->next;
            drop_texture(tc, e, false);
            bs_image_free(&e->load.pixels);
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
    bs_ptr_list_clear(&tc->resident_list, NULL);
    free(tc->order);
    free(tc->verdicts);
    pthread_mutex_destroy(&tc->lock);
    pthread_cond_destroy(&tc->work);
    pthread_cond_destroy(&tc->up_work);
    bs_textures_stats_destroy(tc->stats);
    if (tc->own_store)
        bs_art_store_close(tc->store);
    free(tc->art_dir);
    free(tc);
}

/* ---- Asking ------------------------------------------------------------------- */

static entry *want(bs_textures *tc, const char *handle, bs_art_variant v, bool visible)
{
    if (!tc->art_dir || !handle)
        return NULL;
    entry *e = find(tc, handle, v, true);
    /* Once a frame on each list at most; a visible ask after a prefetch's
     * also goes on want_now (UR-9; dispatch skips what isn't E_WANTED). */
    bs_texsched_list l = bs_texsched_list_for(visible, e->state == E_WANTED, e->listed_now == tc->frame + 1,
                                              e->listed_soon == tc->frame + 1);
    if (l == BS_TEXSCHED_LIST_NOW) {
        e->listed_now = tc->frame + 1;
        bs_ptr_list_push(&tc->want_now, e);
    } else if (l == BS_TEXSCHED_LIST_SOON) {
        e->listed_soon = tc->frame + 1;
        bs_ptr_list_push(&tc->want_soon, e);
    }
    if (e->item.last_wanted != tc->frame)
        e->item.rank = tc->asks++; /* its first ask this frame */
    e->item.last_wanted = tc->frame;
    return e;
}

const bs_texture *bs_textures_get(bs_textures *tc, const char *handle, bs_art_variant v)
{
    entry *e = want(tc, handle, v, true);
    if (e) {
        /* For the log: from a card coming on screen to its art being ready
         * while it still is. */
        if (e->item.drawn != tc->frame && e->item.drawn != tc->frame + 1)
            e->asked_ms = 0;
        e->item.drawn = tc->frame + 1;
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
    return e && e->state == E_READY ? &e->load.tex : NULL;
}

const bs_texture *bs_textures_get_card(bs_textures *tc, const char *handle, bs_art_variant v)
{
    bool waiting = false;
    if (tc->art_dir && handle) {
        entry *e = find(tc, handle, v, false);
        bool on = e && e->item.drawn && (e->item.drawn == tc->frame || e->item.drawn == tc->frame + 1); /* last frame, or this one */
        waiting = on && e->asked_ms > 0;
        bs_textures_stats_card(tc->stats, !on, false, false);
    }
    const bs_texture *tex = bs_textures_get(tc, handle, v);
    if (!tex && tc->art_dir && handle) {
        entry *e = find(tc, handle, v, false);
        if (e && e->state != E_MISSING) {
            bool came_on_bare = !waiting && e->asked_ms > 0; /* came on screen without its art */
            bs_textures_stats_card(tc->stats, false, true, came_on_bare);
            if (came_on_bare)
                e->card = true;
        }
    }
    return tex;
}

void bs_textures_read_counts(bs_textures *tc, bs_textures_counts *out)
{
    *out = (bs_textures_counts){0};
    if (tc)
        bs_textures_stats_read_counts(tc->stats, out);
}

size_t bs_textures_card_latencies(const bs_textures *tc, size_t from, size_t to, double *out, size_t max)
{
    return tc ? bs_textures_stats_card_latencies(tc->stats, from, to, out, max) : 0;
}

void bs_textures_set_artwork(bs_textures *tc, bs_artwork *artwork) { tc->artwork = artwork; }

bool bs_textures_directed(const bs_textures *tc) { return tc->directed; }

void bs_textures_ask(bs_textures *tc, const char *handle, bs_art_variant v)
{
    want(tc, handle, v, true);
}

void bs_textures_prefetch(bs_textures *tc, const char *handle, bs_art_variant v)
{
    want(tc, handle, v, false);
}

bool bs_textures_art_ready(bs_textures *tc, const char *handle)
{
    bool due = false;
    for (int v = 0; v < BS_ART_VARIANT_COUNT; v++) {
        entry *e = find(tc, handle, (bs_art_variant)v, false);
        bool changed = false;
        if (e && e->state == E_MISSING) {
            e->state = E_WANTED;
            changed = true;
        } else if (e && e->state == E_QUEUED && !e->recheck) {
            e->recheck = true;
            changed = true;
        }
        /* Asked for by the last frame: tc->frame has moved on since. */
        due |= changed && e->item.last_wanted + 1 == tc->frame;
    }
    return due;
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
    const bs_image *img = &e->load.pixels;
    bool storage = tc->up_storage;
    int levels = e->load.mips ? bs_image_mip_levels(img->w, img->h) : 1;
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
        bs_textures_stats_made(tc->stats, bs_mono_ms() - m0);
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

/* Decoded pixels done with: freed by a loader (a large free is up to
 * several ms on the loop), or here when there are none. */
static void free_pixels(bs_textures *tc, bs_image *img)
{
    if (!img->px)
        return;
    double t0 = bs_mono_ms();
    if (tc->thread_count) {
        pthread_mutex_lock(&tc->lock);
        bs_ptr_list_push(&tc->trash, img->px);
        pthread_cond_signal(&tc->work);
        pthread_mutex_unlock(&tc->lock);
        *img = (bs_image){0};
    } else {
        bs_image_free(img);
    }
    bs_textures_stats_step(tc->stats, BS_TSTEP_FREE, bs_mono_ms() - t0);
}

/* A new estimate from a sample; a stall (the thread preempted) is clipped,
 * as it says little about the next step. */
static double estimate(double est, double sample, double weight)
{
    if (sample > 2 * est + 0.05)
        sample = 2 * est + 0.05;
    return (1 - weight) * est + weight * sample;
}

/* The staging ring, made in the first begin_frame; false if it can't be
 * (then nothing uploads: logged). */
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

/* The waiting texture to upload next (bs_texsched_next_upload: on screen
 * most lately first); NULL if none, or if it may not start now
 * (bs_texsched_upload_gate: prefetched art that would take the resident
 * cap's last room, or new storage when `fresh` is false). */
static entry *next_waiting(bs_textures *tc, bool fresh)
{
    int best = bs_texsched_next_upload((const bs_texsched_item *const *)tc->waiting.items, tc->waiting.count,
                                       tc->frame, tc->directed);
    if (best < 0)
        return NULL;
    entry *e = tc->waiting.items[best];
    bool in_pool = pooled(tc, e->load.pixels.w, e->load.pixels.h, e->load.levels) >= 0;
    if (bs_texsched_upload_gate(&e->item, tc->frame, tc->directed, tc->resident_bytes, cap_bytes(tc), in_pool, fresh) !=
        BS_TEXSCHED_GO)
        return NULL;
    tc->waiting.items[best] = tc->waiting.items[--tc->waiting.count];
    return e;
}

/* Its texture, with storage for every level (a dropped one of the same
 * size if there is one: making storage is the costly part, 1-3 ms under
 * Mesa). True if it made new storage. */
static bool start_upload(bs_textures *tc, entry *e)
{
    const bs_image *img = &e->load.pixels;
    GLuint id = 0;
    int i = pooled(tc, img->w, img->h, e->load.levels);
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
        glTexStorage2D(GL_TEXTURE_2D, e->load.levels, GL_RGBA8, img->w, img->h);
    for (int l = 0; !tc->storage && l < e->load.levels; l++) {
        int w = img->w >> l > 0 ? img->w >> l : 1, h = img->h >> l > 0 ? img->h >> l : 1;
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, e->load.levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, e->load.levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    e->load.tex = (bs_texture){.id = id, .w = img->w, .h = img->h};
    e->state = E_UPLOADING;
    e->load.up_level = e->load.up_row = 0;
    tc->resident++;
    tc->resident_bytes += e->item.bytes; /* the pixels' bytes: the texture's */
    bs_textures_stats_bytes(tc->stats, tc->resident_bytes, tc->decoded_bytes);
    return !reused;
}

/* Ticket 57: on winbox (NVIDIA) the first card's new storage at
 * launch took 21-40 ms (a 240x360 poster with mips): the driver's first
 * storage of that size. Once the
 * first frame is on screen, storage of the size Home's first poster and
 * landscape cards decode at on this framebuffer (texture_rules.h), with
 * their mip chains, is made and pooled, where those uploads take it. The
 * first frame doesn't wait for it, and the art for it is still decoding
 * on the loaders meanwhile (asked for at the first frame's end). Only
 * when the loop uploads: the upload thread makes storage off the loop. */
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
    if (tc->gl_thread || !tc->storage || tc->fb_w <= 0 || tc->fb_h <= 0) {
        BS_LOG_I("ui", "art: no storage made for the first cards (%s)",
                 tc->gl_thread  ? "the upload thread makes it"
                 : !tc->storage ? "no texture storage"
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
        if (e->variant != first_cards[k].variant || tc->first_logged[k])
            continue;
        tc->first_logged[k] = true;
        if (!made && tc->first_ids[k] && e->load.tex.id == tc->first_ids[k])
            BS_LOG_I("ui", "art: the first %s card's upload took the storage made after the first frame (%dx%d), "
                           "no new storage",
                     first_cards[k].name, e->load.pixels.w, e->load.pixels.h);
        else
            BS_LOG_I("ui", "art: the first %s card's upload %s %.2f ms (%dx%d%s)", first_cards[k].name,
                     made ? "made new storage" : "took other pooled storage", took, e->load.pixels.w, e->load.pixels.h,
                     e->load.levels > 1 ? " with mips" : "");
        tc->first_ids[k] = 0;
    }
}

/* The next rows of tc->cur's current level, at most max_bytes (at least
 * a row), staged and copied into the texture; false if the ring is full. */
static bool upload_chunk(bs_textures *tc, struct up_frame *f, size_t max_bytes)
{
    double t0 = bs_mono_ms();
    entry *e = tc->cur;
    bool first = e->load.up_level == 0 && e->load.up_row == 0;
    int l = e->load.up_level;
    int w = e->load.pixels.w >> l > 0 ? e->load.pixels.w >> l : 1, h = e->load.pixels.h >> l > 0 ? e->load.pixels.h >> l : 1;
    size_t row = (size_t)w * 4;
    int rows = (int)(max_bytes / row);
    if (rows < 1)
        rows = 1;
    if (rows > h - e->load.up_row)
        rows = h - e->load.up_row;
    size_t n = row * (size_t)rows, off;
    if (!ring_take(tc, f, n, &off))
        return false;
    const uint8_t *src =
        e->load.pixels.px + bs_image_mip_offset(e->load.pixels.w, e->load.pixels.h, l) + row * (size_t)e->load.up_row;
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
    glBindTexture(GL_TEXTURE_2D, e->load.tex.id);
    glTexSubImage2D(GL_TEXTURE_2D, l, 0, e->load.up_row, w, rows, GL_RGBA, GL_UNSIGNED_BYTE,
                    (const void *)(uintptr_t)off);
    double t2 = bs_mono_ms();
    bs_textures_stats_step(tc->stats, BS_TSTEP_COPY, t1 - t0);
    bs_textures_stats_step(tc->stats, BS_TSTEP_SUB, t2 - t1);
    bs_art_io_add(e->load.io_slot, BS_ART_IO_UPLOAD, (uint64_t)((t2 - t0) * 1e6));
    bs_textures_stats_step(tc->stats, first ? BS_TSTEP_FIRST : BS_TSTEP_CHUNK, t2 - t0);
    /* The chunks' CPU rate, and what a first chunk costs beyond it (a
     * driver may allocate the storage there). */
    double rate_ms = (double)n / MIB * tc->cpu_ms_per_mib;
    if (first)
        tc->first_ms = estimate(tc->first_ms, t2 - t0 > rate_ms ? t2 - t0 - rate_ms : 0, 0.2);
    else
        tc->cpu_ms_per_mib = estimate(tc->cpu_ms_per_mib, (t2 - t0) / ((double)n / MIB), 0.1);
    f->bytes += n;
    e->load.up_row += rows;
    if (e->load.up_row == h) {
        e->load.up_level++;
        e->load.up_row = 0;
    }
    if (e->load.up_level == e->load.levels) { /* all of it: drawn once this frame's fence signals */
        free_pixels(tc, &e->load.pixels);
        tc->decoded_bytes -= e->item.bytes;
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
            bs_textures_stats_count(tc->stats, BS_TSTAT_LOOP_UPLOADS, 1);
        }
        tc->ring_used -= f->ring_bytes;
        if (!tc->ring_used)
            tc->ring_head = 0;
        tc->frame_first = (tc->frame_first + 1) % FRAMES;
        tc->frame_count--;
    }
    bs_textures_stats_step(tc->stats, BS_TSTEP_RETIRE, bs_mono_ms() - began);
}

/* This frame's chunk size: what its measured CPU and GPU time a MB fit in
 * CHUNK_TARGET_MS or a quarter of the budget (32-256 KB), so a frame fills
 * its budget in several small steps. */
static size_t chunk_bytes(const bs_textures *tc, double budget_ms)
{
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
    if (e && e->load.up_level == 0 && e->load.up_row == 0)
        ms += tc->first_ms;
    return ms;
}

/* This frame's uploads: chunks until CPU time plus estimated GPU time
 * reaches budget_ms, after at least one step (a chunk, or a texture's
 * storage).
 *
 * The budget holds for each step, not only for their sum (ticket 27):
 * the time since t0_frame (finished loads taken, frames
 * retired) counts; a step is taken only if its estimate (measured: chunks
 * a MB, a first chunk, new storage) fits what is left; chunks are sized to
 * a fraction of the budget; and new storage needs a frame that hasn't
 * spent a quarter of its budget, and its estimate to fit what is left;
 * storage that doesn't fit is made alone in its frame, at most once in as
 * many frames as it takes budgets (BS_TEXSCHED_STARVE_FRAMES at most), so art still
 * comes while things move. Later in a frame, new storage is made if its
 * estimate fits what is left (bs_fit_may_make_storage): a poster's, about
 * 0.1 ms, after a poster's chunks. First-step-only held a first pass down
 * the Movies grid to one new texture a frame. */
static bool loop_uploads(bs_textures *tc, double t0_frame, double now_ms, double budget_ms)
{
    int out = tc->frame_count;
    if (tc->frame_count)
        retire_frames(tc, now_ms, RETIRE_MAX);
    bool retired = tc->frame_count < out;
    if ((!tc->cur && !tc->waiting.count) || tc->frame_count == FRAMES)
        return retired;
    if (!ring_ready(tc)) { /* logged: the cards keep their placeholders */
        for (size_t i = 0; i < tc->waiting.count; i++) {
            entry *e = tc->waiting.items[i];
            free_pixels(tc, &e->load.pixels);
            tc->decoded_bytes -= e->item.bytes;
            e->state = E_MISSING;
        }
        tc->waiting.count = 0;
        return true;
    }
    double t0 = bs_mono_ms();
    double base = t0_frame;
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
        if (!tc->cur) {
            /* Storage costlier than the budget (iris at 4K: 2-3 ms) is
             * spread out, alone in its frame; later in a frame the median
             * of the last few decides, so the odd slow one doesn't shut
             * posters' 0.1 ms out for long (bs_texsched_storage_step). */
            size_t known = tc->make_recent_n < MAKE_RECENT ? tc->make_recent_n : MAKE_RECENT;
            double recent = known ? bs_fit_median(tc->make_recent, known) : tc->make_ms;
            bs_texsched_storage st =
                bs_texsched_storage_step(!stepped, cost, budget_ms, tc->make_ms, recent, tc->made_frame, tc->frame);
            bool alone = st.alone;
            tc->cur = next_waiting(tc, st.may_make);
            if (!tc->cur)
                break;
            double m0 = bs_mono_ms();
            bool made = start_upload(tc, tc->cur);
            double took = bs_mono_ms() - m0;
            bs_textures_stats_step(tc->stats, made ? BS_TSTEP_MAKE : BS_TSTEP_REUSE, took);
            bs_art_io_add(tc->cur->load.io_slot, BS_ART_IO_UPLOAD, (uint64_t)(took * 1e6));
            if (made) {
                bs_textures_stats_made(tc->stats, took);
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
        if (stepped && cost + chunk_ms(tc, n) > budget_ms) {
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
    bs_textures_stats_loop_frame(tc->stats, took);
    return retired || stepped;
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
        /* All that is queued (at most BS_TEXSCHED_MAX_QUEUED), then one wait on the GPU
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
            e->load.tex = (bs_texture){.id = gl_upload(tc, e), .w = e->load.pixels.w, .h = e->load.pixels.h};
            bs_art_io_add(e->load.io_slot, BS_ART_IO_UPLOAD, bs_art_io_now() - u0);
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
            bs_art_io_add(e->load.io_slot, BS_ART_IO_UPLOAD, waited);
        tc->up_head = 0;
        entry *last = batch;
        for (entry *e = batch; e; e = e->job_next) {
            bs_image_free(&e->load.pixels);
            last = e;
        }
        double took = bs_mono_ms() - t0;
        pthread_mutex_lock(&tc->lock);
        bs_textures_stats_batch(tc->stats, n, took);
        last->job_next = tc->results;
        tc->results = batch;
        __atomic_store_n(&tc->results_waiting, true, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&tc->lock);
        bs_ui_wake(BS_WAKE_LOADER);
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
    int a = bs_switch_auto("BIGSCREEN_UPLOAD_THREAD");
    if (a < 0 ? !bs_upload_thread_by_default() : a == 0)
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

static bool over_cap(const bs_textures *tc) { return tc->resident_bytes > cap_bytes(tc); }

static size_t decoded_cap(const bs_textures *tc)
{
    return bs_fit_scale_cap(DECODED_CAP_1080P, tc->fb_w, tc->fb_h, DECODED_CAP_MAX_FACTOR);
}

/* The rules' scratch, for n items. */
static void scratch_for(bs_textures *tc, size_t n)
{
    if (n <= tc->scratch_n)
        return;
    size_t want = tc->scratch_n ? tc->scratch_n : 64;
    while (want < n)
        want *= 2;
    tc->order = bs_xrealloc(tc->order, want * sizeof *tc->order);
    tc->verdicts = bs_xrealloc(tc->verdicts, want * sizeof *tc->verdicts);
    tc->scratch_n = want;
}

/* Every E_READY entry, in tc->resident_list (and scratch for as many). */
static void list_resident(bs_textures *tc)
{
    tc->resident_list.count = 0;
    for (size_t i = 0; i < BUCKETS; i++)
        for (entry *e = tc->buckets[i]; e; e = e->next)
            if (e->state == E_READY)
                bs_ptr_list_push(&tc->resident_list, e);
    scratch_for(tc, tc->resident_list.count);
}

static void evicted(bs_textures *tc, entry *e, gone_kind why)
{
    drop_texture(tc, e, true);
    e->state = E_WANTED;
    e->gone = why;
    e->gone_frame = tc->frame;
    bs_textures_stats_count(tc->stats, BS_TSTAT_EVICTED, 1);
}

/* At a frame's end, over the cap: the least lately wanted textures go
 * (not wanted this frame or the last), then, direction-aware, the
 * window's prefetched art not on screen lately, farthest first, rather
 * than the window holding more than the cap (bs_texsched_evict). */
static void evict(bs_textures *tc)
{
    if (!over_cap(tc))
        return;
    list_resident(tc);
    size_t from_window = 0;
    size_t n = bs_texsched_evict((const bs_texsched_item *const *)tc->resident_list.items, tc->resident_list.count,
                                 tc->frame, tc->directed, BS_TEXSCHED_RECENT_FRAMES, tc->resident_bytes, cap_bytes(tc),
                                 tc->order, &from_window);
    for (size_t i = 0; i < n; i++)
        evicted(tc, tc->resident_list.items[tc->order[i]], G_CAP);
    bs_textures_stats_count(tc->stats, BS_TSTAT_EVICTED_SOON, from_window);
}

static void forget_decoded(bs_textures *tc, entry *e)
{
    free_pixels(tc, &e->load.pixels);
    tc->decoded_bytes -= e->item.bytes;
    e->state = E_WANTED;
    e->gone = G_STALE;
    e->gone_frame = tc->frame;
    bs_textures_stats_count(tc->stats, BS_TSTAT_DROPPED, 1);
}

/* Decoded art nobody asked for lately goes back to "load when asked"
 * rather than spending the upload budget, and what waits is capped
 * (bs_texsched_prune_waiting). */
static void prune_waiting(bs_textures *tc)
{
    size_t n = tc->waiting.count;
    scratch_for(tc, n);
    if (!bs_texsched_prune_waiting((const bs_texsched_item *const *)tc->waiting.items, n, tc->frame, tc->directed,
                                   tc->decoded_bytes, decoded_cap(tc), tc->verdicts))
        return;
    size_t kept = 0;
    for (size_t i = 0; i < n; i++) {
        entry *e = tc->waiting.items[i];
        if (tc->verdicts[i] == BS_TEXSCHED_KEEP) {
            tc->waiting.items[kept++] = e;
            continue;
        }
        forget_decoded(tc, e);
        if (tc->verdicts[i] == BS_TEXSCHED_DROP_LEFT_WINDOW)
            bs_textures_stats_count(tc->stats, BS_TSTAT_DROPPED_SOON, 1);
    }
    tc->waiting.count = kept;
}

/* The visible list's loads in the order they go to the loaders: art drawn
 * this frame without it first (UR-19), into tc->order. */
static size_t visible_order(bs_textures *tc)
{
    scratch_for(tc, tc->want_now.count);
    return bs_texsched_visible_order((const bs_texsched_item *const *)tc->want_now.items, tc->want_now.count, tc->frame,
                                     tc->order);
}

/* The fixed margin: a list's loads at the queue's end, in `order` (NULL:
 * as listed), while there is room in the queue. */
static void dispatch(bs_textures *tc, bs_ptr_list *list, const size_t *order)
{
    for (size_t i = 0; i < list->count && tc->queued < BS_TEXSCHED_MAX_QUEUED; i++) {
        entry *e = list->items[order ? order[i] : i];
        if (e->state != E_WANTED)
            continue;
        e->state = E_QUEUED;
        e->item.queued_at = tc->frame + 1;
        tc->queued++;
        pthread_mutex_lock(&tc->lock);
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

/* Loads not started yet that no painter asked for this frame (out of the
 * window, or scrolled past) are cancelled: they go back to "load when
 * asked". The rest are put in order (bs_texsched_order_jobs): on screen
 * first, then prefetches as asked (nearest first). Under the lock. */
static void sort_jobs(bs_textures *tc)
{
    bs_texsched_item *jobs[BS_TEXSCHED_MAX_QUEUED];
    size_t n = 0, order[BS_TEXSCHED_MAX_QUEUED];
    bool kept[BS_TEXSCHED_MAX_QUEUED] = {false};
    pthread_mutex_lock(&tc->lock);
    for (entry *e = tc->jobs; e && n < BS_TEXSCHED_MAX_QUEUED; e = e->job_next)
        jobs[n++] = &e->item;
    size_t k = bs_texsched_order_jobs(jobs, n, tc->frame, order);
    for (size_t i = 0; i < k; i++)
        kept[order[i]] = true;
    for (size_t i = 0; i < n; i++) {
        if (kept[i])
            continue;
        entry *e = (entry *)jobs[i];
        e->state = E_WANTED;
        e->item.soon = false;
        tc->queued--;
        bs_textures_stats_count(tc->stats, BS_TSTAT_CANCELLED, 1);
    }
    tc->jobs = k ? (entry *)jobs[order[0]] : NULL;
    tc->jobs_tail = k ? (entry *)jobs[order[k - 1]] : NULL;
    for (size_t i = 0; i < k; i++)
        ((entry *)jobs[order[i]])->job_next = i + 1 < k ? (entry *)jobs[order[i + 1]] : NULL;
    pthread_mutex_unlock(&tc->lock);
}

/* Queues one load where bs_texsched_job_slot puts it: on screen ahead of
 * every prefetch not started yet, a prefetch last. */
static void enqueue(bs_textures *tc, entry *e, bool soon)
{
    e->state = E_QUEUED;
    e->item.soon = soon;
    e->item.queued_at = tc->frame + 1;
    e->job_next = NULL;
    tc->queued++;
    pthread_mutex_lock(&tc->lock);
    const bs_texsched_item *jobs[BS_TEXSCHED_MAX_QUEUED];
    size_t n = 0;
    for (entry *j = tc->jobs; j && n < BS_TEXSCHED_MAX_QUEUED; j = j->job_next)
        jobs[n++] = &j->item;
    size_t slot = bs_texsched_job_slot(jobs, n, soon);
    entry *at = slot ? (entry *)jobs[slot - 1] : NULL; /* insert after it; NULL = at the head */
    e->job_next = at ? at->job_next : tc->jobs;
    if (at)
        at->job_next = e;
    else
        tc->jobs = e;
    if (!e->job_next)
        tc->jobs_tail = e;
    pthread_cond_signal(&tc->work);
    pthread_mutex_unlock(&tc->lock);
}

/* Evicts textures nobody wanted in the last BS_TEXSCHED_RECENT_FRAMES,
 * least lately wanted first, until `need` bytes are free or none are left
 * (bs_texsched_make_room). */
static bool make_room(bs_textures *tc, size_t need)
{
    list_resident(tc);
    size_t n = bs_texsched_make_room((const bs_texsched_item *const *)tc->resident_list.items, tc->resident_list.count,
                                     tc->frame, BS_TEXSCHED_RECENT_FRAMES, need, tc->order);
    for (size_t i = 0; i < n; i++)
        evicted(tc, tc->resident_list.items[tc->order[i]], G_ROOM);
    return n > 0;
}

static bs_texsched_load load_now(const bs_textures *tc)
{
    return (bs_texsched_load){.cap = cap_bytes(tc),
                              .decoded_cap = decoded_cap(tc),
                              .resident_bytes = tc->resident_bytes,
                              .decoded_bytes = tc->decoded_bytes,
                              .avg = avg_bytes(tc),
                              .queued = tc->queued,
                              .loop_uploads = !tc->gl_thread};
}

/* Bytes the prefetches may bring in this frame without pushing art out
 * of the caps (bs_texsched_prefetch_room), first evicting, a batch at a
 * time, what nobody wanted lately (bs_texsched_room_wanted), so art wanted
 * lately stays and the cap holds. */
static size_t prefetch_room(bs_textures *tc)
{
    bs_texsched_load s = load_now(tc);
    size_t want = bs_texsched_room_wanted(&s);
    if (want && tc->frame >= tc->room_next) {
        if (!make_room(tc, want))
            tc->room_next = tc->frame + ROOM_RETRY_FRAMES; /* nothing old: don't look again for a while */
        s = load_now(tc);
    }
    return bs_texsched_prefetch_room(&s);
}

/* This frame's loads: on screen first (visible_order), then prefetches
 * (in the order the painters asked, nearest first) while a loader slot
 * stays free for visible art and the caps have room. */
static void dispatch_directed(bs_textures *tc)
{
    sort_jobs(tc);
    size_t n = visible_order(tc);
    for (size_t i = 0; i < n && tc->queued < BS_TEXSCHED_MAX_QUEUED; i++) {
        entry *e = tc->want_now.items[tc->order[i]];
        if (e->state == E_WANTED)
            enqueue(tc, e, false);
    }
    /* Spare capacity only: none while art on screen still waits. */
    if (!tc->want_soon.count || !bs_texsched_prefetch_open(tc->queued, tc->shown_waiting))
        return;
    size_t room = prefetch_room(tc), avg = avg_bytes(tc);
    size_t i = 0;
    for (; i < tc->want_soon.count && tc->queued < BS_TEXSCHED_SOON_SLOTS && room >= avg; i++) {
        entry *e = tc->want_soon.items[i];
        if (e->state != E_WANTED)
            continue;
        enqueue(tc, e, true);
        room -= avg;
    }
    for (; i < tc->want_soon.count; i++)
        if (((entry *)tc->want_soon.items[i])->state == E_WANTED && room < avg) {
            bs_textures_stats_count(tc->stats, BS_TSTAT_SOON_HELD, 1);
            break;
        }
}

/* Fitted to a framebuffer smaller than the current one (its load started
 * before the framebuffer grew), so too small to keep (UR-5). */
static bool fitted_too_small(const bs_textures *tc, const entry *e, int w)
{
    return tc->fit && tc->fb_w &&
           bs_fit_too_small(fit_kind(e->variant), e->load.stored_w, e->load.stored_h, e->load.reduced, w, tc->fb_w, tc->fb_h);
}

/* Finished loads, and (without the upload thread) this frame's uploads.
 * True when it got anywhere: a result taken, an upload frame retired or
 * an upload step taken (always, with the upload thread). */
static bool take_loads(bs_textures *tc, double now_ms, double budget_ms, bs_tframe kind)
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
        bool uploaded = e->load.tex.id != 0, decoded = e->load.pixels.px != NULL;
        bool small = (uploaded || decoded) && fitted_too_small(tc, e, uploaded ? e->load.tex.w : e->load.pixels.w);
        if (uploaded) { /* on the upload thread: its texture counts from now */
            e->item.bytes = bs_fit_texture_bytes(e->load.tex.w, e->load.tex.h, e->load.mips);
            tc->resident++;
            tc->resident_bytes += e->item.bytes;
        } else if (decoded) {
            e->item.bytes = e->load.bytes;
        }
        switch (bs_texsched_accept(uploaded, decoded, e->recheck, small)) {
        case BS_TEXSCHED_READY:
            became_ready(tc, e, now_ms);
            bs_textures_stats_bytes(tc->stats, tc->resident_bytes, tc->decoded_bytes);
            break;
        case BS_TEXSCHED_DECODED:
            e->state = E_DECODED;
            bs_ptr_list_push(&tc->waiting, e);
            tc->decoded_bytes += e->item.bytes;
            bs_textures_stats_bytes(tc->stats, tc->resident_bytes, tc->decoded_bytes);
            break;
        case BS_TEXSCHED_MISSING:
            e->state = E_MISSING;
            bs_textures_stats_count(tc->stats, e->bad ? BS_TSTAT_BAD_FILES : BS_TSTAT_MISSING, 1);
            e->asked_ms = 0;
            break;
        case BS_TEXSCHED_AGAIN:
            e->state = E_WANTED;
            if (small) { /* loads again at the current size, as set_framebuffer's */
                if (uploaded)
                    drop_texture(tc, e, true);
                else
                    free_pixels(tc, &e->load.pixels);
                e->gone = G_FB;
                e->gone_frame = tc->frame;
            } else {
                /* No file, but the Artwork Pipeline said it wrote one
                 * meanwhile: a frame asks for it again. Today only a frame
                 * does, so one the last frame asked for counts as ready on
                 * screen (D-loop). */
                if (e->item.last_wanted + 1 == tc->frame)
                    tc->ready_shown++;
                e->asked_ms = 0;
            }
            break;
        }
        e->recheck = false;
    }
    if (tc->waiting.count)
        prune_waiting(tc);
    if (tc->gl_thread)
        return true;
    bool work = done || tc->frame_count || tc->cur || tc->waiting.count;
    if (done)
        bs_textures_stats_step(tc->stats, BS_TSTEP_HANDOFF, bs_mono_ms() - t0);
    bool progressed = loop_uploads(tc, t0, now_ms, budget_ms) || done;
    if (work)
        bs_textures_stats_frame(tc->stats, kind, bs_mono_ms() - t0, budget_ms, tc->frame);
    return progressed;
}

void bs_textures_begin_frame(bs_textures *tc, double now_ms, double budget_ms)
{
    if (!tc->ring_early) {
        /* The first frame, no art loaded yet: the staging ring (16 MB) is
         * made now, not on the frame that uploads the first art, and with
         * it what the first cards' storage needs to know (tc->storage).
         * A warm-up texture made here too (ticket 27) did not take the
         * driver's first-storage cost off the first card on winbox
         * (2026-11-13), so it is gone. */
        tc->ring_early = true;
        if (!tc->gl_thread)
            ring_ready(tc);
    }
    take_loads(tc, now_ms, budget_ms, budget_ms < BS_UPLOAD_BUDGET_IDLE_MS ? BS_TFRAME_ANIMATING : BS_TFRAME_IDLE);
    tc->pump_blocked = false; /* a frame moves the cap's room and storage's turn */
    tc->ready_shown = 0;
    bs_textures_stats_begin_frame(tc->stats, tc->frame);
}

bool bs_textures_pump(bs_textures *tc, double now_ms, double budget_ms)
{
    tc->pump_blocked = bs_fit_pump_blocked(take_loads(tc, now_ms, budget_ms, BS_TFRAME_PUMP), tc->frame_count);
    glFlush(); /* no swap follows: start the copies now */
    bool shown = tc->ready_shown > 0;
    tc->ready_shown = 0;
    return shown;
}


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
            if ((e->state != E_READY && e->state != E_DECODED) || !e->load.reduced)
                continue;
            int w = e->state == E_READY ? e->load.tex.w : e->load.pixels.w;
            if (!bs_fit_too_small(fit_kind(e->variant), e->load.stored_w, e->load.stored_h, e->load.reduced, w, fb_w, fb_h))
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

/* Ticket 41: storage of a backdrop's size (one level), made now and put
 * in the pool, where the next upload of that size takes it. Made even
 * with one of that size pooled already: it is also the driver's first
 * allocation since playback (a mode switch back, mpv's video freed),
 * which may cost what the session's very first did, and that cost
 * belongs here rather than on a frame. ms, or -1 if it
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
                if (e->item.drawn && e->item.drawn == tc->frame) {
                    e->item.pinned = true;
                    bs_ptr_list_push(&tc->pinned, e);
                    ready += e->state == E_READY;
                    bytes += e->state == E_READY ? e->item.bytes : 0;
                }
        BS_LOG_I("ui", "playback screen up: the screen beneath showed %zu art textures (%zu on the GPU, %.1f MB), "
                       "kept across playback",
                 tc->pinned.count, ready, (double)bytes / MIB);
        return 0;
    }
    /* Back: unpinned (the page asks for them again in its first frame),
     * and storage the next backdrop will need, made before that frame. */
    size_t kept = 0;
    int bw = 0, bh = 0;
    for (size_t i = 0; i < tc->pinned.count; i++) {
        entry *e = tc->pinned.items[i];
        e->item.pinned = false;
        kept += e->state == E_READY;
        if (e->state == E_READY && e->variant == BS_ART_BACKDROP && !e->load.mips && e->load.tex.w * e->load.tex.h > bw * bh)
            bw = e->load.tex.w, bh = e->load.tex.h;
    }
    size_t shown = tc->pinned.count;
    bs_ptr_list_clear(&tc->pinned, NULL);
    if (!bw)
        bw = tc->fb_w, bh = tc->fb_h;
    double made = make_return_storage(tc, bw, bh);
    bs_textures_stats_returned(tc->stats, tc->frame, made);
    char storage[96];
    if (made >= 0)
        snprintf(storage, sizeof storage, "storage for a %dx%d backdrop made and pooled in %.2f ms", bw, bh, made);
    else
        snprintf(storage, sizeof storage, "%s",
                 tc->gl_thread ? "storage made on the upload thread" : "no storage made (no texture storage)");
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
        size_t n = visible_order(tc);
        dispatch(tc, &tc->want_now, n ? tc->order : NULL);
        if (tc->decoded_bytes < decoded_cap(tc))
            dispatch(tc, &tc->want_soon, NULL);
    }
    tc->asks = 0;
    tc->shown_waiting = 0;
    bs_ptr_list_clear(&tc->want_now, NULL);
    bs_ptr_list_clear(&tc->want_soon, NULL);
    evict(tc);
    tc->frame++;
}

bool bs_textures_uploads_pending(bs_textures *tc)
{
    return __atomic_load_n(&tc->results_waiting, __ATOMIC_ACQUIRE) ||
           (!tc->pump_blocked && (tc->waiting.count || tc->cur || tc->frame_count));
}
