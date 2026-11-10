/* The renderer's texture cache; see textures.h. */
#include "ui/textures.h"

#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/art_codec.h"
#include "ui/mono.h"
#include "ui/ui.h"
#include "ui/upload_context_os.h"

#define BUCKETS 8192
#define LOADERS 2
#define MAX_QUEUED 6 /* loads handed to the loaders at once */
#define POOL 16      /* dropped textures kept for reuse by the next of the same size */
#define HURRY_EVERY_MS 1000.0 /* a missing texture on screen asks the Artwork Pipeline again after this */
#define UPLOAD_IDLE_S 2 /* the upload thread parks its GL context after this long with nothing to upload */

typedef enum entry_state {
    E_WANTED,  /* not loaded; load when asked for */
    E_QUEUED,  /* with a loader */
    E_DECODED, /* pixels waiting for upload */
    E_READY,   /* on the GPU */
    E_MISSING, /* no file (yet) or unreadable; waits for art_ready */
} entry_state;

typedef struct entry {
    char *handle;
    bs_art_variant variant;
    entry_state state;
    bs_texture tex;
    bs_image pixels;        /* E_DECODED */
    uint64_t last_wanted;   /* frame number */
    uint64_t listed;        /* frame number + 1 it went on a want list; 0 = never */
    bool recheck;           /* art_ready came while queued: a miss isn't final */
    double hurried_ms;      /* monotonic ms it last asked the pipeline to hurry; 0 = never */
    struct entry *next;     /* bucket chain */
    struct entry *job_next; /* loader queue / results */
} entry;

struct bs_textures {
    char *art_dir;
    bs_artwork *artwork; /* to hurry art on screen that isn't made yet; may be NULL */
    entry *buckets[BUCKETS];
    uint64_t frame;
    size_t resident;
    /* Asked for this frame and not loaded: visible first, then nearby. */
    bs_ptr_list want_now, want_soon;
    int queued;     /* E_QUEUED count */
    bs_texture pool[POOL]; /* dropped, storage kept (allocating it is ~0.7 ms) */
    /* With the upload thread: a fence the loop's context set when it pooled
     * the texture, so the upload thread's context doesn't overwrite it
     * while a frame that drew it may still be on the GPU. */
    GLsync pool_fence[POOL];
    int pool_count;
    /* For the log. Evicted textures were off screen and go back to
     * E_WANTED, so they load again if asked for; missing = loads that
     * found no file (the card keeps its placeholder until art_ready). */
    size_t uploads, evictions, missing;
    double upload_ms_total, upload_ms_max; /* each upload on the loop; each batch on the upload thread */
    size_t batches;
    size_t decoded; /* E_DECODED count */
    /* Shared with the loaders. */
    pthread_mutex_t lock;
    pthread_cond_t work;
    entry *jobs, *results; /* singly linked, LIFO is fine */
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
    bool up_lost;   /* its context couldn't be made again: the loop uploads */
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
        pthread_mutex_unlock(&tc->lock);
        /* Only the loader touches e->pixels while E_QUEUED. */
        char *error = NULL;
        if (!bs_image_load(path, 0, 0, &e->pixels, &error))
            e->pixels = (bs_image){0};
        else if (e->pixels.channels == 3)
            expand_rgba(&e->pixels);
        free(error);
        free(path);
        pthread_mutex_lock(&tc->lock);
        if (tc->gl_thread && !tc->up_lost && e->pixels.px) {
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

bs_textures *bs_textures_create(const char *art_dir)
{
    bs_textures *tc = bs_xcalloc(1, sizeof *tc);
    pthread_mutex_init(&tc->lock, NULL);
    pthread_cond_init(&tc->work, NULL);
    pthread_cond_init(&tc->up_work, NULL);
    if (art_dir) {
        tc->art_dir = bs_xstrdup(art_dir);
        if (start_upload_thread(tc))
            BS_LOG_I("ui", "art uploads on their own thread (a shared GL context)");
        for (int i = 0; i < LOADERS; i++)
            if (pthread_create(&tc->threads[tc->thread_count], NULL, loader_main, tc) == 0)
                tc->thread_count++;
    }
    return tc;
}

static void drop_texture(bs_textures *tc, entry *e, bool keep)
{
    if (e->tex.id) {
        if (tc->gl_thread)
            pthread_mutex_lock(&tc->lock);
        bool pooled = keep && tc->pool_count < POOL;
        if (pooled) {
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
    if (tc->batches)
        BS_LOG_I("ui",
                 "art textures: %zu uploads (with mipmaps) on the upload thread in %zu batches, each waited out on "
                 "the GPU: %.2f ms mean, %.2f ms max a batch",
                 tc->uploads, tc->batches, tc->upload_ms_total / tc->batches, tc->upload_ms_max);
    else if (tc->uploads)
        BS_LOG_I("ui", "art textures: %zu uploads (with mipmaps) on the loop thread, %.2f ms mean, %.2f ms max",
                 tc->uploads, tc->upload_ms_total / tc->uploads, tc->upload_ms_max);
    if (tc->uploads || tc->missing)
        BS_LOG_I("ui",
                 "art textures: %zu evicted off screen over the %d-texture cap (loaded again when wanted), "
                 "%zu loads found no file yet (placeholder until the art is made); no upload is skipped or lost",
                 tc->evictions, BS_TEXTURES_MAX, tc->missing);
    for (size_t i = 0; i < BUCKETS; i++) {
        for (entry *e = tc->buckets[i], *next; e; e = next) {
            next = e->next;
            drop_texture(tc, e, false);
            bs_image_free(&e->pixels);
            free(e->handle);
            free(e);
        }
    }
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

/* The GL work of an upload: a texture with the image and its mipmaps. On
 * the upload thread (pool under the lock) or the loop's. */
static GLuint gl_upload(bs_textures *tc, const bs_image *img)
{
    bool storage = epoxy_gl_version() >= 42 || epoxy_has_gl_extension("GL_ARB_texture_storage");
    GLuint id = 0;
    GLsync fence = NULL;
    if (tc->gl_thread)
        pthread_mutex_lock(&tc->lock);
    for (int i = 0; storage && i < tc->pool_count; i++) {
        if (tc->pool[i].w == img->w && tc->pool[i].h == img->h) {
            id = tc->pool[i].id;
            fence = tc->pool_fence[i];
            tc->pool_count--;
            tc->pool[i] = tc->pool[tc->pool_count];
            tc->pool_fence[i] = tc->pool_fence[tc->pool_count];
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
    /* RGBA8 (the loader expanded RGB), so the driver copies rather than
     * converts; immutable storage for the whole mip chain, then the GPU
     * makes the mipmaps. */
    int levels = 1;
    for (int d = img->w > img->h ? img->w : img->h; d > 1; d /= 2)
        levels++;
    /* Through a pixel buffer: the driver only copies the bytes into it,
     * and the copy into the (tiled) texture happens on the GPU. Straight
     * from client memory, Mesa tiles on the CPU: 1.5-5 ms per poster here. */
    GLuint pbo;
    glGenBuffers(1, &pbo);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)((size_t)img->w * img->h * 4), img->px, GL_STREAM_DRAW);
    if (storage) {
        if (!reused)
            glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, img->w, img->h);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img->w, img->h, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img->w, img->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glDeleteBuffers(1, &pbo);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return id;
}

static void count_upload(bs_textures *tc, size_t n, double took)
{
    tc->uploads += n;
    tc->upload_ms_total += took;
    if (took > tc->upload_ms_max)
        tc->upload_ms_max = took;
}

/* On the loop thread, without the upload thread. */
static void upload(bs_textures *tc, entry *e, double now_ms)
{
    double t0 = bs_mono_ms();
    bs_image *img = &e->pixels;
    GLuint id = gl_upload(tc, img);
    e->tex = (bs_texture){.id = id, .w = img->w, .h = img->h, .ready_ms = now_ms};
    e->state = E_READY;
    bs_image_free(img);
    tc->resident++;
    tc->decoded--;
    count_upload(tc, 1, bs_mono_ms() - t0);
}

/* Upload thread: until something comes to upload or `stop`, at most
 * UPLOAD_IDLE_S if `timed`; false if that time ran out. Under the lock. */
static bool upload_wait(bs_textures *tc, bool timed)
{
    if (!timed) {
        while (!tc->stop && !tc->upq)
            pthread_cond_wait(&tc->up_work, &tc->lock);
        return true;
    }
    struct timespec until;
    timespec_get(&until, TIME_UTC); /* the condition variable's clock */
    until.tv_sec += UPLOAD_IDLE_S;
    while (!tc->stop && !tc->upq)
        if (pthread_cond_timedwait(&tc->up_work, &tc->lock, &until) != 0) /* ETIMEDOUT */
            return tc->stop || tc->upq;
    return true;
}

/* Upload thread, its context gone: everything queued goes to the loop with
 * its pixels, as do the loaders' results from now on. Under the lock. */
static void upload_give_up(bs_textures *tc)
{
    BS_LOG_W("ui", "uploading art on the loop thread from now on");
    tc->up_lost = true;
    for (entry *e = tc->upq, *next; e; e = next) {
        next = e->job_next;
        e->job_next = tc->results;
        tc->results = e;
    }
    tc->upq = NULL;
    __atomic_store_n(&tc->results_waiting, true, __ATOMIC_RELEASE);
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
    /* Idle: after UPLOAD_IDLE_S with nothing to upload, the context is
     * parked (destroyed on Windows) and the thread blocks with no timeout
     * until the next upload, which makes it again. */
    bool idle = false, parked = false;
    double last_ms = bs_mono_ms();
    while (!tc->stop) {
        if (!tc->upq) {
            if (!upload_wait(tc, !idle)) {
                idle = true;
                pthread_mutex_unlock(&tc->lock);
                parked = bs_upload_context_park(tc->up_ctx);
                if (parked)
                    BS_LOG_I("ui", "upload context released after %.1f s idle", (bs_mono_ms() - last_ms) / 1000.0);
                pthread_mutex_lock(&tc->lock);
            }
            continue;
        }
        if (parked) {
            pthread_mutex_unlock(&tc->lock);
            double t0 = bs_mono_ms();
            bool ok = bs_upload_context_make_current(tc->up_ctx);
            if (ok)
                BS_LOG_I("ui", "upload context made again in %.1f ms", bs_mono_ms() - t0);
            pthread_mutex_lock(&tc->lock);
            if (!ok) {
                upload_give_up(tc);
                pthread_mutex_unlock(&tc->lock);
                bs_ui_wake();
                return NULL;
            }
            parked = false;
        }
        idle = false;
        /* All that is queued (at most MAX_QUEUED), then one wait on the GPU
         * for the lot, rather than a round trip each. */
        entry *batch = tc->upq;
        tc->upq = NULL;
        pthread_mutex_unlock(&tc->lock);
        double t0 = bs_mono_ms();
        size_t n = 0;
        for (entry *e = batch; e; e = e->job_next, n++)
            e->tex = (bs_texture){.id = gl_upload(tc, &e->pixels), .w = e->pixels.w, .h = e->pixels.h};
        /* On the GPU before the loop may draw them. */
        GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        GLenum waited;
        do /* complete, however long it takes: the loop must never sample a half-written texture */
            waited = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        while (waited == GL_TIMEOUT_EXPIRED);
        if (waited == GL_WAIT_FAILED)
            glFinish();
        glDeleteSync(fence);
        entry *last = batch;
        for (entry *e = batch; e; e = e->job_next) {
            bs_image_free(&e->pixels);
            last = e;
        }
        last_ms = bs_mono_ms();
        pthread_mutex_lock(&tc->lock);
        count_upload(tc, n, last_ms - t0);
        tc->batches++;
        last->job_next = tc->results;
        tc->results = batch;
        __atomic_store_n(&tc->results_waiting, true, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&tc->lock);
        bs_ui_wake();
        pthread_mutex_lock(&tc->lock);
    }
    pthread_mutex_unlock(&tc->lock);
    bs_upload_context_release(tc->up_ctx);
    return NULL;
}

/* A context sharing the current one, for the upload thread; false = none
 * (upload_context_os.h: no surfaceless EGL contexts, not EGL, or WGL refused it). */
static bool start_upload_thread(bs_textures *tc)
{
    if (getenv("BIGSCREEN_UPLOAD_THREAD") && strcmp(getenv("BIGSCREEN_UPLOAD_THREAD"), "0") == 0)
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

/* Drops the least recently wanted textures (not wanted this frame) while
 * over the cap. */
static void evict(bs_textures *tc)
{
    if (tc->resident <= BS_TEXTURES_MAX)
        return;
    bs_ptr_list old = {0};
    for (size_t i = 0; i < BUCKETS; i++)
        for (entry *e = tc->buckets[i]; e; e = e->next)
            if (e->state == E_READY && e->last_wanted + 1 < tc->frame)
                bs_ptr_list_push(&old, e);
    qsort(old.items, old.count, sizeof *old.items, cmp_last_wanted);
    for (size_t i = 0; i < old.count && tc->resident > BS_TEXTURES_MAX; i++) {
        entry *e = old.items[i];
        drop_texture(tc, e, true);
        e->state = E_WANTED;
        tc->evictions++;
    }
    bs_ptr_list_clear(&old, NULL);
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
        e->job_next = tc->jobs;
        tc->jobs = e;
        pthread_cond_signal(&tc->work);
        pthread_mutex_unlock(&tc->lock);
    }
}

void bs_textures_begin_frame(bs_textures *tc, double now_ms, double budget_ms)
{
    /* Finished loads. */
    pthread_mutex_lock(&tc->lock);
    entry *done = tc->results;
    tc->results = NULL;
    __atomic_store_n(&tc->results_waiting, false, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&tc->lock);
    for (entry *e = done, *next; e; e = next) {
        next = e->job_next;
        tc->queued--;
        if (e->tex.id) { /* uploaded on the upload thread */
            e->tex.ready_ms = now_ms;
            e->state = E_READY;
            tc->resident++;
        } else if (e->pixels.px) {
            e->state = E_DECODED;
            tc->decoded++;
        } else {
            e->state = e->recheck ? E_WANTED : E_MISSING;
            tc->missing += !e->recheck;
        }
        e->recheck = false;
    }
    /* Uploads under the budget. Everything decoded was wanted within the
     * last few frames, so order doesn't matter much. */
    double start = bs_mono_ms();
    bool first = true;
    for (size_t i = 0; i < BUCKETS && tc->decoded; i++) {
        for (entry *e = tc->buckets[i]; e; e = e->next) {
            if (e->state != E_DECODED)
                continue;
            if (!first && bs_mono_ms() - start >= budget_ms)
                return;
            upload(tc, e, now_ms);
            first = false;
        }
    }
}

void bs_textures_end_frame(bs_textures *tc)
{
    /* The loads asked for while drawing, visible ones first. */
    dispatch(tc, &tc->want_now);
    dispatch(tc, &tc->want_soon);
    bs_ptr_list_clear(&tc->want_now, NULL);
    bs_ptr_list_clear(&tc->want_soon, NULL);
    evict(tc);
    tc->frame++;
}

bool bs_textures_uploads_pending(bs_textures *tc)
{
    return tc->decoded || __atomic_load_n(&tc->results_waiting, __ATOMIC_ACQUIRE);
}
