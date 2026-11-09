/* The renderer's texture cache; see textures.h. */
#include "ui/textures.h"

#include <epoxy/gl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/art_codec.h"
#include "ui/mono.h"
#include "ui/ui.h"

#define BUCKETS 8192
#define LOADERS 2
#define MAX_QUEUED 6 /* loads handed to the loaders at once */
#define POOL 16      /* dropped textures kept for reuse by the next of the same size */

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
    struct entry *next;     /* bucket chain */
    struct entry *job_next; /* loader queue / results */
} entry;

struct bs_textures {
    char *art_dir;
    entry *buckets[BUCKETS];
    uint64_t frame;
    size_t resident;
    /* Asked for this frame and not loaded: visible first, then nearby. */
    bs_ptr_list want_now, want_soon;
    int queued;     /* E_QUEUED count */
    bs_texture pool[POOL]; /* dropped, storage kept (allocating it is ~0.7 ms) */
    int pool_count;
    size_t uploads, evictions; /* for the log */
    double upload_ms_total, upload_ms_max;
    size_t decoded; /* E_DECODED count */
    /* Shared with the loaders. */
    pthread_mutex_t lock;
    pthread_cond_t work;
    entry *jobs, *results; /* singly linked, LIFO is fine */
    bool stop;
    pthread_t threads[LOADERS];
    int thread_count;
    bool results_waiting; /* mirror of results != NULL, read without the lock by the loop */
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

bs_textures *bs_textures_create(const char *art_dir)
{
    bs_textures *tc = bs_xcalloc(1, sizeof *tc);
    pthread_mutex_init(&tc->lock, NULL);
    pthread_cond_init(&tc->work, NULL);
    if (art_dir) {
        tc->art_dir = bs_xstrdup(art_dir);
        for (int i = 0; i < LOADERS; i++)
            if (pthread_create(&tc->threads[tc->thread_count], NULL, loader_main, tc) == 0)
                tc->thread_count++;
    }
    return tc;
}

static void drop_texture(bs_textures *tc, entry *e, bool keep)
{
    if (e->tex.id) {
        if (keep && tc->pool_count < POOL) {
            tc->pool[tc->pool_count++] = e->tex;
        } else {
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
    if (tc->uploads)
        BS_LOG_I("ui", "art textures: %zu uploads (with mipmaps), %.2f ms mean, %.2f ms max; %zu dropped", tc->uploads,
                 tc->upload_ms_total / tc->uploads, tc->upload_ms_max, tc->evictions);
    pthread_mutex_lock(&tc->lock);
    tc->stop = true;
    pthread_cond_broadcast(&tc->work);
    pthread_mutex_unlock(&tc->lock);
    for (int i = 0; i < tc->thread_count; i++)
        pthread_join(tc->threads[i], NULL);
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
    }
    bs_ptr_list_clear(&tc->want_now, NULL);
    bs_ptr_list_clear(&tc->want_soon, NULL);
    pthread_mutex_destroy(&tc->lock);
    pthread_cond_destroy(&tc->work);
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
    return e && e->state == E_READY ? &e->tex : NULL;
}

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

static void upload(bs_textures *tc, entry *e, double now_ms)
{
    double t0 = bs_mono_ms();
    bs_image *img = &e->pixels;
    bool storage = epoxy_gl_version() >= 42 || epoxy_has_gl_extension("GL_ARB_texture_storage");
    GLuint id = 0;
    for (int i = 0; storage && i < tc->pool_count; i++) {
        if (tc->pool[i].w == img->w && tc->pool[i].h == img->h) {
            id = tc->pool[i].id;
            tc->pool[i] = tc->pool[--tc->pool_count];
            break;
        }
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
    e->tex = (bs_texture){.id = id, .w = img->w, .h = img->h, .ready_ms = now_ms};
    e->state = E_READY;
    bs_image_free(img);
    tc->resident++;
    tc->decoded--;
    double took = bs_mono_ms() - t0;
    tc->uploads++;
    tc->upload_ms_total += took;
    if (took > tc->upload_ms_max)
        tc->upload_ms_max = took;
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
        if (e->pixels.px) {
            e->state = E_DECODED;
            tc->decoded++;
        } else {
            e->state = e->recheck ? E_WANTED : E_MISSING;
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
