/* Dropped art textures kept for reuse; see texture_pool.h. */
#include "ui/texture_pool.h"

#include <epoxy/gl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "ui/texture_rules.h"

#define POOL 16 /* dropped textures kept for reuse by the next of the same size and levels */
/* ... and their bytes, at most, at 1080p; 4x that at 4K. Outside the
 * resident cap (UR-16): 16 backdrops would be 133 MB over it at 1080p. */
#define POOL_CAP_1080P (24u << 20)
#define POOL_CAP_MAX_FACTOR 4.0

struct bs_texture_pool {
    pthread_mutex_t lock; /* taken only while shared */
    bool shared;
    int fb_w, fb_h;
    bs_texture tex[POOL];
    int levels[POOL];
    /* While shared: a fence the loop's context set when it pooled the
     * texture, so the upload thread's context doesn't overwrite it while
     * a frame that drew it may still be on the GPU. */
    GLsync fence[POOL];
    int count;
};

bs_texture_pool *bs_texture_pool_create(void)
{
    bs_texture_pool *p = bs_xcalloc(1, sizeof *p);
    pthread_mutex_init(&p->lock, NULL);
    return p;
}

void bs_texture_pool_destroy(bs_texture_pool *p)
{
    if (!p)
        return;
    for (int i = 0; i < p->count; i++) {
        GLuint id = p->tex[i].id;
        glDeleteTextures(1, &id);
        if (p->fence[i])
            glDeleteSync(p->fence[i]);
    }
    pthread_mutex_destroy(&p->lock);
    free(p);
}

void bs_texture_pool_set_shared(bs_texture_pool *p, bool shared) { p->shared = shared; }

static void lock(bs_texture_pool *p)
{
    if (p->shared)
        pthread_mutex_lock(&p->lock);
}

static void unlock(bs_texture_pool *p)
{
    if (p->shared)
        pthread_mutex_unlock(&p->lock);
}

static size_t cap(const bs_texture_pool *p) { return bs_fit_scale_cap(POOL_CAP_1080P, p->fb_w, p->fb_h, POOL_CAP_MAX_FACTOR); }

static size_t held(const bs_texture_pool *p)
{
    size_t bytes = 0;
    for (int i = 0; i < p->count; i++)
        bytes += bs_fit_texture_bytes(p->tex[i].w, p->tex[i].h, p->levels[i] > 1);
    return bytes;
}

/* Under the lock, GL context current: the oldest go (they may be a size
 * nothing asks for now) until at most max_count are held and extra_bytes
 * more fit under the cap. */
static void trim(bs_texture_pool *p, int max_count, size_t extra_bytes)
{
    while (p->count && (p->count > max_count || held(p) + extra_bytes > cap(p))) {
        GLuint old = p->tex[0].id;
        glDeleteTextures(1, &old);
        if (p->fence[0])
            glDeleteSync(p->fence[0]);
        p->count--;
        memmove(p->tex, p->tex + 1, (size_t)p->count * sizeof p->tex[0]);
        memmove(p->fence, p->fence + 1, (size_t)p->count * sizeof p->fence[0]);
        memmove(p->levels, p->levels + 1, (size_t)p->count * sizeof p->levels[0]);
    }
}

/* A smaller framebuffer's smaller cap holds from now, not from the next
 * put (Codex R2T-2). */
void bs_texture_pool_set_framebuffer(bs_texture_pool *p, int fb_w, int fb_h)
{
    lock(p);
    p->fb_w = fb_w;
    p->fb_h = fb_h;
    trim(p, POOL, 0);
    unlock(p);
}

/* Keeps the GL calls inside the lock, as before the pool had a file: the
 * delete, the fence and its flush. */
void bs_texture_pool_put(bs_texture_pool *p, bs_texture tex, int levels)
{
    size_t bytes = bs_fit_texture_bytes(tex.w, tex.h, levels > 1);
    lock(p);
    bool fits = bytes <= cap(p); /* in an empty pool: else the pool isn't emptied for it */
    if (fits)
        trim(p, POOL - 1, bytes); /* full: room for it */
    bool kept = p->count < POOL && held(p) + bytes <= cap(p);
    if (kept) {
        GLsync fence = NULL;
        if (p->shared) {
            fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            glFlush(); /* so the other context's wait can see it signal */
        }
        p->levels[p->count] = levels;
        p->fence[p->count] = fence;
        p->tex[p->count++] = tex;
    }
    unlock(p);
    if (!kept) {
        GLuint id = tex.id;
        glDeleteTextures(1, &id);
    }
}

static int find(const bs_texture_pool *p, int w, int h, int levels)
{
    for (int i = 0; i < p->count; i++)
        if (p->tex[i].w == w && p->tex[i].h == h && p->levels[i] == levels)
            return i;
    return -1;
}

bool bs_texture_pool_has(const bs_texture_pool *p, int w, int h, int levels) { return find(p, w, h, levels) >= 0; }

unsigned bs_texture_pool_take(bs_texture_pool *p, int w, int h, int levels, void **fence)
{
    *fence = NULL;
    lock(p);
    int i = find(p, w, h, levels);
    unsigned id = 0;
    if (i >= 0) {
        id = p->tex[i].id;
        *fence = p->fence[i];
        p->count--;
        p->tex[i] = p->tex[p->count];
        p->fence[i] = p->fence[p->count];
        p->levels[i] = p->levels[p->count];
    }
    unlock(p);
    return id;
}

size_t bs_texture_pool_bytes(bs_texture_pool *p)
{
    lock(p);
    size_t bytes = held(p);
    unlock(p);
    return bytes;
}
