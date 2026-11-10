/* The renderer's texture cache; see textures.h. */
#include "ui/textures.h"

#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/art_codec.h"
#include "ui/mono.h"
#include "ui/texture_rules.h"
#include "ui/ui.h"
#include "ui/upload_context_os.h"

#define BUCKETS 8192
#define LOADERS 2
#define MAX_QUEUED 6 /* loads handed to the loaders at once */
#define POOL 16      /* dropped textures kept for reuse by the next of the same size and levels */
#define STALE_FRAMES 30 /* decoded art nobody asked for in this many frames is dropped before its upload */
/* Decoded art waiting for upload, at most (bytes) at 1080p; 4x that at 4K,
 * where the art isn't fitted smaller. */
#define DECODED_CAP_1080P (48u << 20)
#define DECODED_CAP_MAX_FACTOR 4.0
#define RESIDENT_CAP_MAX_FACTOR 2.0 /* BS_TEXTURES_MAX_MB at 1080p, twice that at 4K */
#define UP_RING_BYTES (32u << 20) /* the upload thread's staging buffer */
#define LAT_MAX 8192 /* art-ready samples kept for the log */
#define HURRY_EVERY_MS 1000.0 /* a missing texture on screen asks the Artwork Pipeline again after this */
/* Uploads on the loop thread (no upload thread): */
#define CHUNK_BYTES (256 * 1024) /* rows of one mip level staged and uploaded at a time */
#define RING_BYTES (16u << 20)   /* the staging pixel buffer, reused as frames' fences signal */
#define RING_ALIGN 256
#define FRAMES 8                 /* frames whose uploads may be on the GPU at once */
#define MIB (1024.0 * 1024.0)
#define GPU_MS_PER_MIB_PRIOR 0.5 /* until GL timestamps have measured it */

typedef enum entry_state {
    E_WANTED,  /* not loaded; load when asked for */
    E_QUEUED,  /* with a loader */
    E_DECODED, /* pixels waiting for upload */
    E_UPLOADING, /* loop thread: its storage made, chunks going up; drawn once its fence signals */
    E_READY,   /* on the GPU */
    E_MISSING, /* no file (yet) or unreadable; waits for art_ready */
} entry_state;

typedef struct entry {
    char *handle;
    bs_art_variant variant;
    entry_state state;
    bs_texture tex;
    bs_image pixels;        /* E_DECODED; for the loop thread with its mip levels after (levels) */
    int levels;             /* mip levels in pixels: 0 = level 0 only (the GPU makes the rest) */
    int up_level, up_row;   /* E_UPLOADING: the next chunk */
    uint64_t last_wanted;   /* frame number */
    uint64_t drawn;         /* frame number + 1 a painter last asked for it to draw; 0 = never */
    uint64_t listed;        /* frame number + 1 it went on a want list; 0 = never */
    bool recheck;           /* art_ready came while queued: a miss isn't final */
    double hurried_ms;      /* monotonic ms it last asked the pipeline to hurry; 0 = never */
    struct entry *next;     /* bucket chain */
    struct entry *job_next; /* loader queue / results */
    int stored_w, stored_h; /* the file's size, before any fit */
    bool mips;              /* its texture has a mip chain */
    bool reduced;           /* decoded smaller than the file (fitted to the framebuffer) */
    size_t bytes;           /* pixels held while decoded; the texture's bytes while resident */
    double asked_ms;        /* a painter first asked for it to draw and it wasn't ready; 0 = not waiting */
} entry;

struct bs_textures {
    char *art_dir;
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
    size_t resident_peak, decoded_peak, dropped;
    size_t makes, slow_makes[2]; /* new storage; of it over 1 ms, over 4 ms */
    double makes_ms_total, makes_ms_max;
    /* Asked for this frame and not loaded: visible first, then nearby. */
    bs_ptr_list want_now, want_soon;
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
    size_t evictions, missing;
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
    struct up_frame {
        GLsync fence;     /* after the frame's chunks */
        GLuint q[2];      /* GL timestamps around them */
        size_t bytes;     /* pixels uploaded */
        size_t ring_bytes; /* ring space used, padding included */
        entry *done;      /* textures whose last chunk went in this frame */
    } frames[FRAMES];
    int frame_first, frame_count;
    double gpu_ms_per_mib; /* the uploads' GPU time, measured */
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
    pthread_mutex_lock(&tc->lock);
    while (!tc->stop) {
        entry *e = tc->jobs;
        if (!e) {
            pthread_cond_wait(&tc->work, &tc->lock);
            continue;
        }
        tc->jobs = e->job_next;
        char *path = bs_art_variant_path(tc->art_dir, e->handle, e->variant);
        fit_ctx fit = {.kind = fit_kind(e->variant), .on = tc->fit, .fb_w = tc->load_fb_w, .fb_h = tc->load_fb_h};
        pthread_mutex_unlock(&tc->lock);
        /* Only the loader touches e->pixels while E_QUEUED. JPEGs come
         * straight out as RGBA, at the size they are drawn. */
        char *error = NULL;
        bs_image_want want = {.fit = fit_size, .ctx = &fit, .rgba = true};
        if (!bs_image_load_as(path, &want, &e->pixels, &error))
            e->pixels = (bs_image){0};
        else if (e->pixels.channels == 3)
            expand_rgba(&e->pixels);
        e->levels = 0;
        if (e->pixels.px) {
            e->stored_w = fit.w ? fit.w : e->pixels.w; /* PNG and WebP: never fitted */
            e->stored_h = fit.h ? fit.h : e->pixels.h;
            e->reduced = e->pixels.w < e->stored_w;
            e->mips = bs_fit_needs_mips(fit.kind, e->stored_w);
            /* The loop uploads the mip levels too, rather than
             * glGenerateMipmap in its frame (gl_thread never changes while
             * loaders run); the upload thread has the GPU make them. */
            e->levels = !e->mips ? 1 : !tc->gl_thread ? bs_image_add_mips(&e->pixels) : 0;
            e->bytes = bs_image_mip_offset(e->pixels.w, e->pixels.h, e->levels > 0 ? e->levels : 1);
        }
        free(error);
        free(path);
        pthread_mutex_lock(&tc->lock);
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
    return NULL;
}

static bool start_upload_thread(bs_textures *tc);

/* An on/off setting from the environment: "0" is off. */
static bool env_on(const char *name)
{
    const char *v = getenv(name);
    return !(v && strcmp(v, "0") == 0);
}

bs_textures *bs_textures_create(const char *art_dir)
{
    bs_textures *tc = bs_xcalloc(1, sizeof *tc);
    tc->fit = env_on("BIGSCREEN_ART_FIT");
    tc->pump = env_on("BIGSCREEN_UPLOAD_PUMP");
    if (!tc->fit || !tc->pump)
        BS_LOG_I("ui", "art %s, %s", tc->fit ? "fitted to the framebuffer" : "at full size (BIGSCREEN_ART_FIT=0)",
                 tc->pump ? "uploaded between frames" : "uploaded in frames only (BIGSCREEN_UPLOAD_PUMP=0)");
    tc->lat = bs_xcalloc(LAT_MAX, sizeof *tc->lat);
    pthread_mutex_init(&tc->lock, NULL);
    pthread_cond_init(&tc->work, NULL);
    pthread_cond_init(&tc->up_work, NULL);
    if (art_dir) {
        tc->art_dir = bs_xstrdup(art_dir);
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
    }
    e->asked_ms = 0;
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

static void drop_texture(bs_textures *tc, entry *e, bool keep)
{
    if (e->tex.id) {
        if (tc->gl_thread)
            pthread_mutex_lock(&tc->lock);
        bool pooled = keep && tc->pool_count < POOL;
        if (pooled) {
            tc->pool_levels[tc->pool_count] = e->mips ? bs_image_mip_levels(e->tex.w, e->tex.h) : 1;
            GLsync fence = NULL;
            if (tc->gl_thread) {
                fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
                glFlush(); /* so the other context's wait can see it signal */
            }
            tc->pool_fence[tc->pool_count] = fence;
            tc->pool[tc->pool_count++] = e->tex;
        }
        if (tc->gl_thread)
            pthread_mutex_unlock(&tc->lock);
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
    free(tc->lat);
    if (tc->thread_uploads || tc->loop_uploads || tc->missing)
        BS_LOG_I("ui",
                 "art textures: %zu evicted off screen over the %d MB cap (loaded again when wanted), "
                 "%zu loads found no file yet (placeholder until the art is made); no upload is skipped or lost",
                 tc->evictions, (int)(bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h,
                                                       RESIDENT_CAP_MAX_FACTOR) >> 20),
                 tc->missing);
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
    for (int i = 0; i < tc->pool_count; i++) {
        GLuint id = tc->pool[i].id;
        glDeleteTextures(1, &id);
        if (tc->pool_fence[i])
            glDeleteSync(tc->pool_fence[i]);
    }
    bs_ptr_list_clear(&tc->want_now, NULL);
    bs_ptr_list_clear(&tc->want_soon, NULL);
    pthread_mutex_destroy(&tc->lock);
    pthread_cond_destroy(&tc->work);
    pthread_cond_destroy(&tc->up_work);
    free(tc->art_dir);
    free(tc);
}

/* ---- Asking ------------------------------------------------------------------- */

static entry *want(bs_textures *tc, const char *handle, bs_art_variant v, bs_ptr_list *list)
{
    if (!tc->art_dir || !handle)
        return NULL;
    entry *e = find(tc, handle, v, true);
    if (e->state == E_WANTED && e->listed != tc->frame + 1) {
        e->listed = tc->frame + 1;
        bs_ptr_list_push(list, e);
    }
    e->last_wanted = tc->frame;
    return e;
}

const bs_texture *bs_textures_get(bs_textures *tc, const char *handle, bs_art_variant v)
{
    entry *e = want(tc, handle, v, &tc->want_now);
    if (e) {
        /* For the log: from a card coming on screen to its art being ready
         * while it still is. */
        if (e->drawn != tc->frame && e->drawn != tc->frame + 1)
            e->asked_ms = 0;
        e->drawn = tc->frame + 1;
        if (e->state != E_READY && e->state != E_MISSING && !e->asked_ms)
            e->asked_ms = tc->now_ms;
    }
    if (e && e->state == E_MISSING && tc->artwork) {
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

void bs_textures_set_artwork(bs_textures *tc, bs_artwork *artwork) { tc->artwork = artwork; }

void bs_textures_prefetch(bs_textures *tc, const char *handle, bs_art_variant v)
{
    want(tc, handle, v, &tc->want_soon);
}

void bs_textures_art_ready(bs_textures *tc, const char *handle)
{
    for (int v = 0; v < BS_ART_VARIANT_COUNT; v++) {
        entry *e = find(tc, handle, (bs_art_variant)v, false);
        if (e && e->state == E_MISSING)
            e->state = E_WANTED;
        else if (e && e->state == E_QUEUED)
            e->recheck = true;
    }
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
        if (x->drawn > b->drawn || (x->drawn == b->drawn && x->last_wanted > b->last_wanted))
            best = i;
    }
    entry *e = tc->waiting.items[best];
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

/* The next rows of tc->cur's current level, at most CHUNK_BYTES, staged
 * and copied into the texture; false if the ring is full. */
static bool upload_chunk(bs_textures *tc, struct up_frame *f)
{
    entry *e = tc->cur;
    int l = e->up_level;
    int w = e->pixels.w >> l > 0 ? e->pixels.w >> l : 1, h = e->pixels.h >> l > 0 ? e->pixels.h >> l : 1;
    size_t row = (size_t)w * 4;
    int rows = (int)(CHUNK_BYTES / row);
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
    glBindTexture(GL_TEXTURE_2D, e->tex.id);
    glTexSubImage2D(GL_TEXTURE_2D, l, 0, e->up_row, w, rows, GL_RGBA, GL_UNSIGNED_BYTE,
                    (const void *)(uintptr_t)off);
    f->bytes += n;
    e->up_row += rows;
    if (e->up_row == h) {
        e->up_level++;
        e->up_row = 0;
    }
    if (e->up_level == e->levels) { /* all of it: drawn once this frame's fence signals */
        bs_image_free(&e->pixels);
        tc->decoded_bytes -= e->bytes;
        e->job_next = f->done;
        f->done = e;
        tc->cur = NULL;
    }
    return true;
}

/* Frames whose fence has signalled: their textures can be drawn, their
 * ring space reused, and their GPU time is known. */
static void retire_frames(bs_textures *tc, double now_ms)
{
    while (tc->frame_count) {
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
}

/* This frame's uploads: chunks until CPU time plus estimated GPU time
 * reaches budget_ms, after at least one step (a chunk, or a texture's
 * storage). New storage is made only as a frame's first step, so at most
 * once a frame and never on top of chunks. */
static void loop_uploads(bs_textures *tc, double now_ms, double budget_ms)
{
    if (tc->frame_count)
        retire_frames(tc, now_ms);
    if ((!tc->cur && !tc->waiting.count) || tc->frame_count == FRAMES)
        return;
    if (!ring_ready(tc)) { /* logged: the cards keep their placeholders */
        for (size_t i = 0; i < tc->waiting.count; i++) {
            entry *e = tc->waiting.items[i];
            bs_image_free(&e->pixels);
            tc->decoded_bytes -= e->bytes;
            e->state = E_MISSING;
        }
        tc->waiting.count = 0;
        return;
    }
    double t0 = bs_mono_ms();
    struct up_frame *f = &tc->frames[(tc->frame_first + tc->frame_count) % FRAMES];
    f->bytes = f->ring_bytes = 0;
    f->done = NULL;
    glQueryCounter(f->q[0], GL_TIMESTAMP);
    bool stepped = false;
    for (;;) {
        double cost = bs_mono_ms() - t0 + (double)f->bytes / MIB * tc->gpu_ms_per_mib;
        if (stepped && cost >= budget_ms)
            break;
        if (!tc->cur) {
            tc->cur = next_waiting(tc, !stepped);
            if (!tc->cur)
                break;
            double m0 = bs_mono_ms();
            if (start_upload(tc, tc->cur))
                count_make(tc, bs_mono_ms() - m0);
            stepped = true;
            continue;
        }
        if (!upload_chunk(tc, f))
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
        size_t n = 0;
        for (entry *e = batch; e; e = e->job_next, n++)
            e->tex = (bs_texture){.id = gl_upload(tc, e), .w = e->pixels.w, .h = e->pixels.h};
        /* On the GPU before the loop may draw them. */
        up_wait_gpu();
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

static bool over_cap(const bs_textures *tc)
{
    return tc->resident_bytes >
           bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, tc->fb_w, tc->fb_h, RESIDENT_CAP_MAX_FACTOR);
}

static size_t decoded_cap(const bs_textures *tc)
{
    return bs_fit_scale_cap(DECODED_CAP_1080P, tc->fb_w, tc->fb_h, DECODED_CAP_MAX_FACTOR);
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
            if (e->state == E_READY && e->last_wanted + 1 < tc->frame)
                bs_ptr_list_push(&old, e);
    qsort(old.items, old.count, sizeof *old.items, cmp_last_wanted);
    for (size_t i = 0; i < old.count && over_cap(tc); i++) {
        entry *e = old.items[i];
        drop_texture(tc, e, true);
        e->state = E_WANTED;
        tc->evictions++;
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
    bs_image_free(&e->pixels);
    tc->decoded_bytes -= e->bytes;
    e->state = E_WANTED;
    tc->dropped++;
}

/* Decoded art nobody asked for lately goes back to "load when asked"
 * rather than spending the upload budget, and what waits is capped. */
static void prune_waiting(bs_textures *tc)
{
    size_t kept = 0;
    for (size_t i = 0; i < tc->waiting.count; i++) {
        entry *e = tc->waiting.items[i];
        if (bs_fit_stale(tc->frame, e->last_wanted, STALE_FRAMES))
            forget_decoded(tc, e);
        else
            tc->waiting.items[kept++] = e;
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

/* Finished loads, and (without the upload thread) this frame's uploads. */
static void take_loads(bs_textures *tc, double now_ms, double budget_ms)
{
    tc->now_ms = now_ms;
    pthread_mutex_lock(&tc->lock);
    entry *done = tc->results;
    tc->results = NULL;
    __atomic_store_n(&tc->results_waiting, false, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&tc->lock);
    for (entry *e = done, *next; e; e = next) {
        next = e->job_next;
        tc->queued--;
        if (e->tex.id) { /* uploaded on the upload thread */
            e->bytes = bs_fit_texture_bytes(e->tex.w, e->tex.h, e->mips);
            became_ready(tc, e, now_ms);
            tc->resident++;
            tc->resident_bytes += e->bytes;
            if (tc->resident_bytes > tc->resident_peak)
                tc->resident_peak = tc->resident_bytes;
        } else if (e->pixels.px) {
            e->state = E_DECODED;
            bs_ptr_list_push(&tc->waiting, e);
            tc->decoded_bytes += e->bytes;
            if (tc->decoded_bytes > tc->decoded_peak)
                tc->decoded_peak = tc->decoded_bytes;
        } else {
            e->state = e->recheck ? E_WANTED : E_MISSING;
            tc->missing += !e->recheck;
            e->asked_ms = 0;
        }
        e->recheck = false;
    }
    if (tc->waiting.count)
        prune_waiting(tc);
    if (!tc->gl_thread)
        loop_uploads(tc, now_ms, budget_ms);
}

void bs_textures_begin_frame(bs_textures *tc, double now_ms, double budget_ms)
{
    take_loads(tc, now_ms, budget_ms);
    tc->ready_shown = 0;
}

bool bs_textures_pump(bs_textures *tc, double now_ms, double budget_ms)
{
    take_loads(tc, now_ms, budget_ms);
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
            if (!e->reduced || (e->state != E_READY && e->state != E_DECODED))
                continue;
            int w = e->state == E_READY ? e->tex.w : e->pixels.w, min_w, min_h;
            bs_fit_min_size(fit_kind(e->variant), e->stored_w, e->stored_h, fb_w, fb_h, &min_w, &min_h);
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
            dropped++;
        }
    }
    if (dropped)
        BS_LOG_I("ui", "framebuffer now %dx%d: %zu art textures load again at the bigger size", fb_w, fb_h, dropped);
}

void bs_textures_end_frame(bs_textures *tc)
{
    /* The loads asked for while drawing, visible ones first; prefetches
     * wait while decoded art piles up. */
    dispatch(tc, &tc->want_now);
    if (tc->decoded_bytes < decoded_cap(tc))
        dispatch(tc, &tc->want_soon);
    bs_ptr_list_clear(&tc->want_now, NULL);
    bs_ptr_list_clear(&tc->want_soon, NULL);
    evict(tc);
    tc->frame++;
}

bool bs_textures_uploads_pending(bs_textures *tc)
{
    return tc->waiting.count || tc->cur || tc->frame_count ||
           __atomic_load_n(&tc->results_waiting, __ATOMIC_ACQUIRE);
}
