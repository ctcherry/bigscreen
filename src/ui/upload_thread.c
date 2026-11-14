/* Art uploads on their own thread; see upload_thread.h. */
#include "ui/upload_thread.h"

#include <epoxy/gl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "platform/art_io.h"
#include "ui/gfx.h"
#include "ui/mono.h"
#include "ui/upload_context_os.h"

#define UP_RING_BYTES (32u << 20) /* the staging buffer */
#define UP_RING_ALIGN 256

struct bs_upload_thread {
    bs_texture_pool *pool;
    bs_textures_stats *stats;
    bs_upload_batch_fn done;
    void *done_ctx;
    bs_upload_context *ctx; /* its context (upload_context_os.h) */
    pthread_t thread;
    /* Under `lock`: */
    pthread_mutex_t lock;
    pthread_cond_t work;
    bs_texture_load *queue; /* submitted, not taken yet (newest first) */
    bool stop;
    int started; /* 0 starting, 1 its context is current, -1 it isn't */
    /* The thread's own: */
    bool storage; /* immutable texture storage, in its context */
    /* Its staging buffer, made once (no buffer a texture, ticket 27: 3-10
     * ms each for a 1080p backdrop on iris); all of it is free again after
     * each batch's wait. */
    bool ring_tried;
    GLuint ring;
    uint8_t *map; /* mapped for good (GL_ARB_buffer_storage), else NULL: glBufferSubData */
    size_t head;
};

/* The staging buffer: made once, mapped for good where
 * GL_ARB_buffer_storage is; NULL map = written with glBufferSubData. */
static bool ring_ready(bs_upload_thread *t)
{
    if (t->ring_tried)
        return t->ring != 0;
    t->ring_tried = true;
    glGenBuffers(1, &t->ring);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, t->ring);
    if (epoxy_gl_version() >= 44 || epoxy_has_gl_extension("GL_ARB_buffer_storage")) {
        GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glBufferStorage(GL_PIXEL_UNPACK_BUFFER, UP_RING_BYTES, NULL, flags);
        t->map = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, UP_RING_BYTES, flags);
    }
    if (!t->map) {
        glDeleteBuffers(1, &t->ring);
        glGenBuffers(1, &t->ring);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, t->ring);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, UP_RING_BYTES, NULL, GL_STREAM_DRAW);
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    t->head = 0;
    return t->ring != 0;
}

/* Waits for everything the upload thread issued. */
static void wait_gpu(void)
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

/* The GL work of one upload: a texture with the image (level 0) and its
 * mipmaps, if it has any; a pooled one waited on first. */
static GLuint upload(bs_upload_thread *t, const bs_texture_load *l)
{
    const bs_image *img = &l->pixels;
    int levels = l->mips ? bs_image_mip_levels(img->w, img->h) : 1;
    void *taken = NULL;
    GLuint id = t->storage ? bs_texture_pool_take(t->pool, img->w, img->h, levels, &taken) : 0;
    GLsync fence = taken;
    if (fence) { /* the loop's last frames with it are done before we write */
        glWaitSync(fence, 0, GL_TIMEOUT_IGNORED);
        glDeleteSync(fence);
    }
    bool reused = id != 0;
    if (!reused)
        glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    if (!reused && t->storage) {
        /* Immutable storage for the whole mip chain. */
        double m0 = bs_mono_ms();
        glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, img->w, img->h);
        bs_textures_stats_made(t->stats, bs_mono_ms() - m0);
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
    if (ring_ready(t) && t->head + n <= UP_RING_BYTES) {
        off = t->head;
        t->head = (t->head + n + UP_RING_ALIGN - 1) / UP_RING_ALIGN * UP_RING_ALIGN;
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, t->ring);
        if (t->map)
            memcpy(t->map + off, img->px, n);
        else
            glBufferSubData(GL_PIXEL_UNPACK_BUFFER, (GLintptr)off, (GLsizeiptr)n, img->px);
    } else {
        glGenBuffers(1, &pbo);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, (GLsizeiptr)n, img->px, GL_STREAM_DRAW);
    }
    const void *at = (const void *)(uintptr_t)off;
    if (t->storage)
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

static void *upload_main(void *arg)
{
    bs_upload_thread *t = arg;
    bool current = bs_upload_context_make_current(t->ctx);
    pthread_mutex_lock(&t->lock);
    t->started = current ? 1 : -1;
    pthread_cond_broadcast(&t->work);
    pthread_mutex_unlock(&t->lock);
    if (!current) {
        bs_upload_context_release(t->ctx);
        return NULL;
    }
    t->storage = epoxy_gl_version() >= 42 || epoxy_has_gl_extension("GL_ARB_texture_storage");
    /* Its context is destroyed only at exit: NVIDIA keeps a driver thread
     * for every context that has existed, and won't make one again sharing
     * a context current on another thread (ticket 24). */
    pthread_mutex_lock(&t->lock);
    while (!t->stop) {
        if (!t->queue) {
            pthread_cond_wait(&t->work, &t->lock);
            continue;
        }
        /* All that is queued (at most BS_TEXSCHED_MAX_QUEUED), then one
         * wait on the GPU for the lot, rather than a round trip each. */
        bs_texture_load *batch = t->queue;
        t->queue = NULL;
        pthread_mutex_unlock(&t->lock);
        double t0 = bs_mono_ms();
        /* The batch's GPU span, for the bench's per-layer timing (ticket 42). */
        GLuint span_q[2] = {0, 0};
        if (bs_gfx_prof_spans_wanted()) {
            glGenQueries(2, span_q);
            glQueryCounter(span_q[0], GL_TIMESTAMP);
        }
        size_t n = 0;
        for (bs_texture_load *l = batch; l; l = l->next, n++) {
            uint64_t u0 = bs_art_io_now();
            l->tex = (bs_texture){.id = upload(t, l), .w = l->pixels.w, .h = l->pixels.h};
            bs_art_io_add(l->io_slot, BS_ART_IO_UPLOAD, bs_art_io_now() - u0);
        }
        /* On the GPU before the loop may draw them. */
        uint64_t w0 = bs_art_io_now();
        if (span_q[0])
            glQueryCounter(span_q[1], GL_TIMESTAMP);
        wait_gpu();
        if (span_q[0]) {
            GLuint64 g0 = 0, g1 = 0;
            glGetQueryObjectui64v(span_q[0], GL_QUERY_RESULT, &g0);
            glGetQueryObjectui64v(span_q[1], GL_QUERY_RESULT, &g1);
            glDeleteQueries(2, span_q);
            bs_gfx_prof_upload_span(g0, g1, t0, bs_mono_ms());
        }
        uint64_t waited = (bs_art_io_now() - w0) / n; /* ticket 37: the batch's wait, shared out */
        for (bs_texture_load *l = batch; l; l = l->next)
            bs_art_io_add(l->io_slot, BS_ART_IO_UPLOAD, waited);
        t->head = 0;
        for (bs_texture_load *l = batch; l; l = l->next)
            bs_image_free(&l->pixels);
        t->done(t->done_ctx, batch, n, bs_mono_ms() - t0); /* no lock held */
        pthread_mutex_lock(&t->lock);
    }
    pthread_mutex_unlock(&t->lock);
    if (t->ring)
        glDeleteBuffers(1, &t->ring); /* unmaps it */
    bs_upload_context_release(t->ctx);
    return NULL;
}

bs_upload_thread *bs_upload_thread_start(bs_texture_pool *pool, bs_textures_stats *stats, bs_upload_batch_fn done,
                                         void *ctx)
{
    bs_upload_context *uc = bs_upload_context_create();
    if (!uc)
        return NULL;
    bs_upload_thread *t = bs_xcalloc(1, sizeof *t);
    t->pool = pool;
    t->stats = stats;
    t->done = done;
    t->done_ctx = ctx;
    t->ctx = uc;
    pthread_mutex_init(&t->lock, NULL);
    pthread_cond_init(&t->work, NULL);
    bool ok = pthread_create(&t->thread, NULL, upload_main, t) == 0;
    if (ok) {
        /* Until its context is current (before any loader runs), so a
         * failure falls back to uploading on the loop thread cleanly. */
        pthread_mutex_lock(&t->lock);
        while (t->started == 0)
            pthread_cond_wait(&t->work, &t->lock);
        ok = t->started > 0;
        pthread_mutex_unlock(&t->lock);
        if (!ok)
            pthread_join(t->thread, NULL);
    }
    if (!ok) {
        bs_upload_context_destroy(uc);
        pthread_mutex_destroy(&t->lock);
        pthread_cond_destroy(&t->work);
        free(t);
        return NULL;
    }
    return t;
}

void bs_upload_thread_submit(bs_upload_thread *t, bs_texture_load *load)
{
    pthread_mutex_lock(&t->lock);
    load->next = t->queue;
    t->queue = load;
    pthread_cond_signal(&t->work);
    pthread_mutex_unlock(&t->lock);
}

void bs_upload_thread_stop(bs_upload_thread *t)
{
    if (!t)
        return;
    pthread_mutex_lock(&t->lock);
    t->stop = true;
    pthread_cond_broadcast(&t->work);
    pthread_mutex_unlock(&t->lock);
    pthread_join(t->thread, NULL);
    bs_upload_context_destroy(t->ctx);
    pthread_mutex_destroy(&t->lock);
    pthread_cond_destroy(&t->work);
    free(t);
}
