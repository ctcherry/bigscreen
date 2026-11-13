/* Per-layer GPU time; see gfx_prof.h. */
#include "ui/gfx_prof.h"

#include <epoxy/gl.h>
#include <stdatomic.h>

const char *const bs_gfx_layer_names[BS_GFX_LAYER_COUNT] = {
    "upload", "clear", "backdrop", "scrim", "cards", "text", "ring", "rail", "premix", "overlay",
    "base-edge", "standin", "card-art", "icons", "up-thread",
};

#define PROF_FRAMES 6
#define PROF_MAX 1024

static struct {
    bool on;
    int level; /* 1 = the coarse layers, 2 = the finer ones too */
    GLuint q[PROF_FRAMES][PROF_MAX + 1];
    unsigned char layer[PROF_FRAMES][PROF_MAX];
    int n[PROF_FRAMES], tag[PROF_FRAMES];
    bool busy[PROF_FRAMES];
    int cur, next;  /* this frame's slot (-1 = not timing it); the next one to use */
    int forced;     /* the layer the renderer named, or -1 */
    int queued;     /* the layer of the queued quads, or -1 */
} P = {.cur = -1, .forced = -1, .queued = -1};

/* A finer layer (gfx.h) as the coarse one it is part of. */
static int prof_coarse(int layer)
{
    switch (layer) {
    case BS_GFX_LAYER_BASE_EDGE:
    case BS_GFX_LAYER_STANDIN:
        return BS_GFX_LAYER_BACKDROP;
    case BS_GFX_LAYER_ART:
    case BS_GFX_LAYER_ICONS:
        return BS_GFX_LAYER_CARDS;
    default:
        return layer;
    }
}

/* The upload thread's batches (path A), for the up-thread layer and the
 * bench's trace (ticket 42): a ring the upload thread writes and the loop
 * reads. A slot read while it's rewritten gives one wrong span in a dev
 * measurement, no more. */
#define SPANS 64
static struct {
    atomic_bool wanted;
    atomic_ullong head;
    atomic_ullong gpu[SPANS][2];
    _Atomic double cpu[SPANS][2];
} US;

bool bs_gfx_prof_spans_wanted(void) { return atomic_load_explicit(&US.wanted, memory_order_relaxed); }

void bs_gfx_prof_upload_span(unsigned long long gpu0, unsigned long long gpu1, double cpu0, double cpu1)
{
    unsigned long long h = atomic_load(&US.head);
    int i = (int)(h % SPANS);
    atomic_store(&US.gpu[i][0], gpu0);
    atomic_store(&US.gpu[i][1], gpu1);
    atomic_store(&US.cpu[i][0], cpu0);
    atomic_store(&US.cpu[i][1], cpu1);
    atomic_store(&US.head, h + 1);
}

static double overlap(double a0, double a1, double b0, double b1)
{
    double lo = a0 > b0 ? a0 : b0, hi = a1 < b1 ? a1 : b1;
    return hi > lo ? hi - lo : 0;
}

/* ms of the recent batches' GPU spans within [t0, t1] (ns). */
static double upload_gpu_overlap(GLuint64 t0, GLuint64 t1)
{
    unsigned long long h = atomic_load(&US.head);
    double ms = 0;
    for (unsigned long long k = h > SPANS ? h - SPANS : 0; k < h; k++) {
        int i = (int)(k % SPANS);
        ms += overlap((double)t0, (double)t1, (double)atomic_load(&US.gpu[i][0]), (double)atomic_load(&US.gpu[i][1])) /
              1e6;
    }
    return ms;
}

bool bs_gfx_prof_upload_span_cpu(unsigned long long k, double *cpu0, double *cpu1)
{
    unsigned long long h = atomic_load(&US.head);
    if (k >= h || h - k > SPANS)
        return false;
    int i = (int)(k % SPANS);
    *cpu0 = atomic_load(&US.cpu[i][0]);
    *cpu1 = atomic_load(&US.cpu[i][1]);
    return true;
}

void bs_gfx_prof_mark(int layer)
{
    int s = P.cur;
    if (s < 0 || P.n[s] >= PROF_MAX)
        return;
    if (P.level < 2)
        layer = prof_coarse(layer);
    glQueryCounter(P.q[s][P.n[s] + 1], GL_TIMESTAMP);
    P.layer[s][P.n[s]++] = (unsigned char)layer;
}

void bs_gfx_prof_mark_queued(void)
{
    if (P.on)
        bs_gfx_prof_mark(P.queued < 0 ? BS_GFX_LAYER_CARDS : P.queued);
}

bool bs_gfx_prof_retag(int auto_layer, int *layer)
{
    if (!P.on)
        return false;
    *layer = P.forced >= 0 ? P.forced : P.level < 2 ? prof_coarse(auto_layer) : auto_layer;
    return *layer != P.queued;
}

void bs_gfx_prof_set_queued(int layer) { P.queued = layer; }

void bs_gfx_prof_frame_start(void)
{
    P.queued = -1;
    P.forced = -1;
    bs_gfx_prof_mark(BS_GFX_LAYER_UPLOAD); /* since the frame began: the art uploads */
}

void bs_gfx_prof_enable(int level)
{
    if (P.on)
        return;
    for (int i = 0; i < PROF_FRAMES; i++)
        glGenQueries(PROF_MAX + 1, P.q[i]);
    P.on = true;
    P.level = level < 2 ? 1 : 2;
    atomic_store(&US.wanted, true);
}

int bs_gfx_prof_level(void) { return P.on ? P.level : 0; }

bool bs_gfx_prof_enabled(void) { return P.on; }

void bs_gfx_prof_layer(bs_gfx_layer layer)
{
    if (P.on)
        P.forced = (int)layer;
}

void bs_gfx_prof_frame_begin(int tag)
{
    P.cur = -1;
    if (!P.on || P.busy[P.next])
        return;
    P.cur = P.next;
    P.n[P.cur] = 0;
    P.tag[P.cur] = tag;
    glQueryCounter(P.q[P.cur][0], GL_TIMESTAMP);
}

void bs_gfx_prof_frame_end(void)
{
    if (P.cur < 0)
        return;
    P.busy[P.cur] = true;
    P.next = (P.next + 1) % PROF_FRAMES;
    P.cur = -1;
}

void bs_gfx_prof_poll(void (*cb)(void *ctx, int tag, const double ms[BS_GFX_LAYER_COUNT]), void *ctx)
{
    if (!P.on)
        return;
    /* Oldest first: the slot after the next one to use. */
    for (int k = 0; k < PROF_FRAMES; k++) {
        int s = (P.next + k) % PROF_FRAMES;
        if (!P.busy[s])
            continue;
        GLint ready = 0;
        glGetQueryObjectiv(P.q[s][P.n[s]], GL_QUERY_RESULT_AVAILABLE, &ready);
        if (!ready)
            break;
        double ms[BS_GFX_LAYER_COUNT] = {0};
        GLuint64 prev = 0, first;
        glGetQueryObjectui64v(P.q[s][0], GL_QUERY_RESULT, &prev);
        first = prev;
        for (int i = 0; i < P.n[s]; i++) {
            GLuint64 t = 0;
            glGetQueryObjectui64v(P.q[s][i + 1], GL_QUERY_RESULT, &t);
            ms[P.layer[s][i]] += (double)(t - prev) / 1e6;
            prev = t;
        }
        ms[BS_GFX_LAYER_UPTHREAD] = upload_gpu_overlap(first, prev);
        P.busy[s] = false;
        cb(ctx, P.tag[s], ms);
    }
}
