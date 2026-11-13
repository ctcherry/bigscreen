/* Art uploads on the loop thread; see upload_loop.h. */
#include "ui/upload_loop.h"

#include <epoxy/gl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/art_io.h"
#include "ui/mono.h"
#include "ui/texture_rules.h"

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

struct up_frame {
    GLsync fence;          /* after the frame's chunks */
    GLuint q[2];           /* GL timestamps around them */
    size_t bytes;          /* pixels uploaded */
    size_t ring_bytes;     /* ring space used, padding included */
    bs_texture_load *done; /* images whose last chunk went in this frame */
};

struct bs_upload_loop {
    bs_texture_pool *pool;
    bs_textures_stats *stats;
    bool storage;         /* immutable texture storage */
    bs_texture_load *cur; /* started, with chunks left */
    bool ring_tried;
    GLuint ring;          /* 0 = none (couldn't make it) */
    uint8_t *ring_map;    /* mapped for good (GL_ARB_buffer_storage), else NULL: mapped per chunk */
    size_t ring_head, ring_used;
    struct up_frame frames[FRAMES];
    int frame_first, frame_count;
    struct up_frame *open; /* between begin and end: this frame's */
    double make_recent[MAKE_RECENT]; /* the last new storage times, for the later-step estimate */
    size_t make_recent_n;
    bs_upload_costs costs;
};

bs_upload_loop *bs_upload_loop_create(bs_texture_pool *pool, bs_textures_stats *stats)
{
    bs_upload_loop *u = bs_xcalloc(1, sizeof *u);
    u->pool = pool;
    u->stats = stats;
    u->storage = epoxy_gl_version() >= 42 || epoxy_has_gl_extension("GL_ARB_texture_storage");
    u->costs = (bs_upload_costs){.cpu_ms_per_mib = CPU_MS_PER_MIB_PRIOR,
                                 .gpu_ms_per_mib = GPU_MS_PER_MIB_PRIOR,
                                 .make_ms = MAKE_MS_PRIOR,
                                 .make_recent_ms = MAKE_MS_PRIOR,
                                 .first_ms = FIRST_MS_PRIOR};
    return u;
}

void bs_upload_loop_destroy(bs_upload_loop *u)
{
    if (!u)
        return;
    for (; u->frame_count; u->frame_count--, u->frame_first = (u->frame_first + 1) % FRAMES)
        glDeleteSync(u->frames[u->frame_first].fence);
    if (u->ring_tried) {
        for (int i = 0; i < FRAMES; i++)
            glDeleteQueries(2, u->frames[i].q);
        glDeleteBuffers(1, &u->ring); /* unmaps it */
    }
    free(u);
}

const bs_upload_costs *bs_upload_loop_costs(const bs_upload_loop *u) { return &u->costs; }

/* A new estimate from a sample; a stall (the thread preempted) is clipped,
 * as it says little about the next step. */
static double estimate(double est, double sample, double weight)
{
    if (sample > 2 * est + 0.05)
        sample = 2 * est + 0.05;
    return (1 - weight) * est + weight * sample;
}

/* The staging ring, made the first time it is needed (the cache asks in
 * its first frame); false if it can't be (then nothing uploads: logged). */
static bool ring_ready(bs_upload_loop *u)
{
    if (u->ring_tried)
        return u->ring != 0;
    u->ring_tried = true;
    for (int i = 0; i < FRAMES; i++)
        glGenQueries(2, u->frames[i].q);
    glGenBuffers(1, &u->ring);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, u->ring);
    if (epoxy_gl_version() >= 44 || epoxy_has_gl_extension("GL_ARB_buffer_storage")) {
        /* Mapped once for good, coherent: a chunk is a memcpy and the copy
         * into the texture reads it on the GPU. */
        GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glBufferStorage(GL_PIXEL_UNPACK_BUFFER, RING_BYTES, NULL, flags);
        u->ring_map = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, RING_BYTES, flags);
    }
    if (!u->ring_map) {
        /* Mapped per chunk, unsynchronised: the fences say what's free. */
        glDeleteBuffers(1, &u->ring);
        glGenBuffers(1, &u->ring);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, u->ring);
        glBufferData(GL_PIXEL_UNPACK_BUFFER, RING_BYTES, NULL, GL_STREAM_DRAW);
    }
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (!u->ring) {
        BS_LOG_E("ui", "no pixel buffer to upload art through: no art");
        return false;
    }
    BS_LOG_I("ui", "art staged through a %u MB pixel buffer, %s", RING_BYTES >> 20,
             u->ring_map ? "mapped for good (GL_ARB_buffer_storage)" : "mapped a chunk at a time");
    return true;
}

/* n bytes of the ring for this frame's chunk, at *off; false if the
 * frames still on the GPU hold too much of it. */
static bool ring_take(bs_upload_loop *u, struct up_frame *f, size_t n, size_t *off)
{
    n = (n + RING_ALIGN - 1) / RING_ALIGN * RING_ALIGN;
    size_t head = u->ring_head, skip = 0;
    if (head + n > RING_BYTES) { /* wrap: the end is left unused until this frame retires */
        skip = RING_BYTES - head;
        head = 0;
    }
    if (u->ring_used + skip + n > RING_BYTES)
        return false;
    u->ring_used += skip + n;
    f->ring_bytes += skip + n;
    u->ring_head = head + n;
    *off = head;
    return true;
}

bs_texture_load *bs_upload_loop_retire(bs_upload_loop *u, int max, int *frames)
{
    bs_texture_load *finished = NULL;
    *frames = 0;
    if (!u->frame_count)
        return NULL;
    double began = bs_mono_ms();
    for (int n = 0; u->frame_count && n < max; n++) {
        struct up_frame *f = &u->frames[u->frame_first];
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
                u->costs.gpu_ms_per_mib = 0.8 * u->costs.gpu_ms_per_mib + 0.2 * per_mib;
        }
        while (f->done) { /* onto the finished list, in the order they finished */
            bs_texture_load *l = f->done;
            f->done = l->next;
            l->next = finished;
            finished = l;
        }
        u->ring_used -= f->ring_bytes;
        if (!u->ring_used)
            u->ring_head = 0;
        u->frame_first = (u->frame_first + 1) % FRAMES;
        u->frame_count--;
        (*frames)++;
    }
    bs_textures_stats_step(u->stats, BS_TSTEP_RETIRE, bs_mono_ms() - began);
    return finished;
}

bool bs_upload_loop_busy(const bs_upload_loop *u) { return u->cur != NULL; }

int bs_upload_loop_fences_out(const bs_upload_loop *u) { return u->frame_count; }

bool bs_upload_loop_can_begin(bs_upload_loop *u, bool *no_ring)
{
    *no_ring = false;
    if (!ring_ready(u)) {
        *no_ring = true;
        return false;
    }
    return u->frame_count < FRAMES;
}

bool bs_upload_loop_has_storage(const bs_upload_loop *u) { return u->storage; }

void bs_upload_loop_begin(bs_upload_loop *u)
{
    struct up_frame *f = &u->frames[(u->frame_first + u->frame_count) % FRAMES];
    f->bytes = f->ring_bytes = 0;
    f->done = NULL;
    glQueryCounter(f->q[0], GL_TIMESTAMP);
    u->open = f;
    size_t known = u->make_recent_n < MAKE_RECENT ? u->make_recent_n : MAKE_RECENT;
    u->costs.make_recent_ms = known ? bs_fit_median(u->make_recent, known) : u->costs.make_ms;
}

void bs_upload_loop_end(bs_upload_loop *u)
{
    struct up_frame *f = u->open;
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if (f && f->bytes) {
        glQueryCounter(f->q[1], GL_TIMESTAMP);
        f->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        u->frame_count++;
    }
    u->open = NULL;
}

double bs_upload_loop_frame_gpu_ms(const bs_upload_loop *u)
{
    return u->open ? (double)u->open->bytes / MIB * u->costs.gpu_ms_per_mib : 0;
}

bool bs_upload_loop_pooled(const bs_upload_loop *u, const bs_texture_load *load)
{
    return u->storage && bs_texture_pool_has(u->pool, load->pixels.w, load->pixels.h, load->levels);
}

/* Its texture, with storage for every level (a dropped one of the same
 * size if there is one: making storage is the costly part, 1-3 ms under
 * Mesa). */
bool bs_upload_loop_start(bs_upload_loop *u, bs_texture_load *load, uint64_t frame, double *ms)
{
    double m0 = bs_mono_ms();
    const bs_image *img = &load->pixels;
    void *fence = NULL;
    GLuint id = u->storage ? bs_texture_pool_take(u->pool, img->w, img->h, load->levels, &fence) : 0;
    (void)fence; /* one context: the pool carries no fence */
    bool reused = id != 0;
    if (!reused)
        glGenTextures(1, &id);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); /* NULL below is "no pixels", not an offset */
    glBindTexture(GL_TEXTURE_2D, id);
    if (!reused && u->storage)
        glTexStorage2D(GL_TEXTURE_2D, load->levels, GL_RGBA8, img->w, img->h);
    for (int l = 0; !u->storage && l < load->levels; l++) {
        int w = img->w >> l > 0 ? img->w >> l : 1, h = img->h >> l > 0 ? img->h >> l : 1;
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, load->levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, load->levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    load->tex = (bs_texture){.id = id, .w = img->w, .h = img->h};
    load->up_level = load->up_row = 0;
    u->cur = load;
    *ms = bs_mono_ms() - m0;
    if (!reused) {
        u->costs.make_ms = estimate(u->costs.make_ms, *ms, 0.2);
        u->make_recent[u->make_recent_n++ % MAKE_RECENT] = *ms;
        u->costs.made_frame = frame + 1;
    }
    return !reused;
}

size_t bs_upload_loop_chunk_bytes(const bs_upload_loop *u, double budget_ms)
{
    double target = budget_ms / 4 < CHUNK_TARGET_MS ? budget_ms / 4 : CHUNK_TARGET_MS;
    double n = target / (u->costs.cpu_ms_per_mib + u->costs.gpu_ms_per_mib) * MIB;
    return n >= CHUNK_BYTES ? CHUNK_BYTES : n <= CHUNK_MIN_BYTES ? CHUNK_MIN_BYTES : (size_t)n;
}

/* The ms the next chunk of `bytes` is expected to take; a texture's first
 * chunk costs more (a driver may allocate the storage then). */
static double chunk_ms(const bs_upload_loop *u, size_t bytes)
{
    double ms = (double)bytes / MIB * (u->costs.cpu_ms_per_mib + u->costs.gpu_ms_per_mib);
    const bs_texture_load *l = u->cur;
    if (l && l->up_level == 0 && l->up_row == 0)
        ms += u->costs.first_ms;
    return ms;
}

size_t bs_upload_loop_fit_chunk(const bs_upload_loop *u, size_t chunk, double left_ms, bool stepped)
{
    if (!stepped || chunk_ms(u, chunk) <= left_ms)
        return chunk;
    /* A smaller last chunk, to what is left of the budget. */
    double left = left_ms - chunk_ms(u, 0); /* a first chunk's extra */
    size_t n = left > 0 ? (size_t)(left / (u->costs.cpu_ms_per_mib + u->costs.gpu_ms_per_mib) * MIB) : 0;
    return n < CHUNK_MIN_BYTES ? 0 : n;
}

bs_upload_chunk bs_upload_loop_chunk(bs_upload_loop *u, size_t max_bytes, bs_texture_load **done)
{
    *done = NULL;
    double t0 = bs_mono_ms();
    struct up_frame *f = u->open;
    bs_texture_load *e = u->cur;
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
    if (!ring_take(u, f, n, &off))
        return BS_UPLOAD_RING_FULL;
    const uint8_t *src = e->pixels.px + bs_image_mip_offset(e->pixels.w, e->pixels.h, l) + row * (size_t)e->up_row;
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, u->ring);
    void *dst = u->ring_map ? u->ring_map + off
                            : glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, (GLintptr)off, (GLsizeiptr)n,
                                               GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (dst) {
        memcpy(dst, src, n);
        if (!u->ring_map)
            glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
    } else {
        glBufferSubData(GL_PIXEL_UNPACK_BUFFER, (GLintptr)off, (GLsizeiptr)n, src);
    }
    double t1 = bs_mono_ms();
    glBindTexture(GL_TEXTURE_2D, e->tex.id);
    glTexSubImage2D(GL_TEXTURE_2D, l, 0, e->up_row, w, rows, GL_RGBA, GL_UNSIGNED_BYTE, (const void *)(uintptr_t)off);
    double t2 = bs_mono_ms();
    bs_textures_stats_step(u->stats, BS_TSTEP_COPY, t1 - t0);
    bs_textures_stats_step(u->stats, BS_TSTEP_SUB, t2 - t1);
    bs_art_io_add(e->io_slot, BS_ART_IO_UPLOAD, (uint64_t)((t2 - t0) * 1e6));
    bs_textures_stats_step(u->stats, first ? BS_TSTEP_FIRST : BS_TSTEP_CHUNK, t2 - t0);
    /* The chunks' CPU rate, and what a first chunk costs beyond it (a
     * driver may allocate the storage there). */
    double rate_ms = (double)n / MIB * u->costs.cpu_ms_per_mib;
    if (first)
        u->costs.first_ms = estimate(u->costs.first_ms, t2 - t0 > rate_ms ? t2 - t0 - rate_ms : 0, 0.2);
    else
        u->costs.cpu_ms_per_mib = estimate(u->costs.cpu_ms_per_mib, (t2 - t0) / ((double)n / MIB), 0.1);
    f->bytes += n;
    e->up_row += rows;
    if (e->up_row == h) {
        e->up_level++;
        e->up_row = 0;
    }
    if (e->up_level < e->levels)
        return BS_UPLOAD_MORE;
    /* All of it: drawn once this frame's fence signals. */
    e->next = f->done;
    f->done = e;
    u->cur = NULL;
    *done = e;
    return BS_UPLOAD_LAST;
}

unsigned bs_upload_loop_premake(bs_upload_loop *u, int w, int h, int levels, double *ms)
{
    *ms = 0;
    if (!u->storage || w <= 0 || h <= 0)
        return 0;
    double t0 = bs_mono_ms();
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); /* the pixel below is client memory */
    glBindTexture(GL_TEXTURE_2D, id);
    glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, w, h);
    /* A pixel into each level, so a driver that allocates lazily does it
     * now. The upload that takes it overwrites every row of every level,
     * and it is drawn only once that upload's fence has signalled, as any
     * pooled texture. */
    static const uint8_t px[4] = {0, 0, 0, 255};
    for (int l = 0; l < levels; l++)
        glTexSubImage2D(GL_TEXTURE_2D, l, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindTexture(GL_TEXTURE_2D, 0);
    *ms = bs_mono_ms() - t0;
    bs_texture_pool_put(u->pool, (bs_texture){.id = id, .w = w, .h = h}, levels);
    return id;
}
