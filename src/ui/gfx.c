/* GL batch drawer; see gfx.h. Shader and SDF from the render-loop spike. */
#include "ui/gfx.h"

#include <epoxy/gl.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/platform.h"
#include "ui/cold_start.h"
#include "ui/icons.h"
#include "ui/mono.h"
#include "ui/program_cache_rules.h"

enum { MODE_RRECT = 0, MODE_GLYPH = 1, MODE_RING = 2, MODE_IMAGE = 3, MODE_SOFT = 4, MODE_MASK = 5 };

typedef struct vtx {
    float x, y;         /* window pixels */
    float u, v;
    float r, g, b, a;   /* premultiplied */
    float lx, ly;       /* pixels from the shape's centre */
    float hx, hy;       /* half size in pixels */
    float rad, mode, width, glow; /* pixels */
} vtx;

#define MAX_VERTS (6 * 8192)

static struct {
    GLuint prog, vao, vbo;
    GLint u_screen;
    GLuint atlas;
    int atlas_size;
    GLuint bound; /* the texture the queued quads sample */
    GLuint mask;  /* the coverage texture icon quads sample, on unit 1 (icons.c) */
    bool masked;  /* a queued quad samples it */
    vtx verts[MAX_VERTS];
    int nv;
    int nb;        /* the queued batch's first vertex (0 unless the frame is deferred) */
    bool noblend;  /* the queued batch is opaque: drawn with blending off */
    int fb_w, fb_h;
    bs_view view;
    float alpha;
    bool clip;     /* a scissor rect is set */
    long draws, frames, draws_max, frame_draws; /* draw calls, for the exit log */
    long last_draws; /* the last frame's, for the bench's trace */
    GLint u_tint[6]; /* on, dim quad, dim alpha, scrim shape, scrim params, scrim quad */
} G;

/* ---- The base pass --------------------------------------------------------
 * The full-canvas layers a screen starts with (the backdrop's one or two
 * images, a scrim or gradient across it, the hold screen's black and dim)
 * are not drawn as blended quads one over another: they are collected
 * while nothing else has been drawn, and composited in one fragment pass
 * over the clear colour (blending off: every pixel written once) or, over
 * the video, in one blended pass. The pass evaluates exactly what the
 * quads would have (their coverage, their interpolated colour or texture
 * coordinate), in float instead of rounding to 8 bits between layers. */
#define BASE_MAX 6
#define BASE_IMAGES 4

typedef struct base_layer {
    float quad[4]; /* x0, y0, x1, y1: the quad, in window pixels */
    float sdf[4];  /* centre and half size of the radius-0 shape */
    float span[4]; /* x0, y0, x1, y1: where a gradient runs (clamped outside) or the image lies */
    float lod;     /* image: the mip level sampled (0 = as the GPU picks) */
    float c0[4], c1[4]; /* premultiplied: gradient ends, or (image) the tint */
    int kind;      /* 0 = gradient across, 1 = gradient down, 2 = image */
    int unit;      /* image: which of the base pass's texture units */
    GLuint tex;    /* image */
    int tw, th;    /* image: the texture's size, if known (0 = not) */
} base_layer;

/* A cross-fade's two images mixed at their own size (premix): the 4K pass
 * then fetches one texel instead of two. */
static struct {
    GLuint prog, fbo, tex;
    GLint a1, a2;
    int w, h;
    bool failed; /* the program didn't link: no premix */
} M;

static struct {
    bool pending;  /* bs_gfx_begin ran and nothing has been drawn yet */
    bool opaque;   /* over the clear colour (else over what's there) */
    float bg[3];
    base_layer l[BASE_MAX];
    int n, images;
    GLuint tex[BASE_IMAGES];
} B;

/* The base programs, by layer list ("i0r0" = image on unit 0 covering by
 * rect 0, "hr1"/"vr1" = gradient across/down by rect 1). */
#define BASE_PROGS 24
typedef struct base_prog {
    char sig[64];
    GLuint prog;
    GLint screen, opaque, bg, q, sh, c0, c1, uv, lod, exact, k, tint[6];
} base_prog;
/* Layer lists whose program didn't link (a driver rejecting the generated
 * shader): not compiled or logged again; base_emit draws them as quads. */
#define BASE_FAILED 16
static struct {
    base_prog p[BASE_PROGS];
    int count;
    char failed[BASE_FAILED][64];
    int nfailed;
} BP;

/* bs_gfx_set_occluder: pixels [x0, x1) x [y0, y1) an opaque shape will
 * cover later this frame, so the base pass leaves them out. */
static struct {
    bool on;
    int x0, y0, x1, y1;
} O;

/* The tint (bs_gfx_set_tint): what lies under an overlay, darkened as the
 * overlay's dim and soft scrim would have darkened it. */
static struct {
    bool on;
    float dim_quad[4], dim_a;
    float scrim_shape[4]; /* centre, half size */
    float scrim_p[4];     /* radius, soft, alpha, - */
    float scrim_quad[4];
} T;

/* ---- Per-layer GPU time (gfx.h) ---- */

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

static void prof_mark(int layer)
{
    int s = P.cur;
    if (s < 0 || P.n[s] >= PROF_MAX)
        return;
    if (P.level < 2)
        layer = prof_coarse(layer);
    glQueryCounter(P.q[s][P.n[s] + 1], GL_TIMESTAMP);
    P.layer[s][P.n[s]++] = (unsigned char)layer;
}

static void prof_tag(int auto_layer);

static const char *vs_src =
    "#version 330 core\n"
    "layout(location=0) in vec2 aPos; layout(location=1) in vec2 aUV; layout(location=2) in vec4 aCol;\n"
    "layout(location=3) in vec4 aLH; layout(location=4) in vec4 aRM;\n"
    "uniform vec2 uScreen;\n"
    "out vec2 vUV; out vec4 vCol; out vec2 vLocal; out vec2 vHalf; out vec4 vRM;\n"
    "void main(){ vUV=aUV; vCol=aCol; vLocal=aLH.xy; vHalf=aLH.zw; vRM=aRM;\n"
    "  gl_Position=vec4(aPos.x/uScreen.x*2.0-1.0, 1.0-aPos.y/uScreen.y*2.0, 0.0, 1.0); }\n";

/* Shared by both fragment shaders: the SDF, and the tint. p is the pixel
 * centre in window pixels from the top left, as the quads' corners are. */
#define FS_COMMON \
    "#version 330 core\n" \
    "uniform vec2 uScreen;\n" \
    "uniform int uTintOn; uniform vec4 uDimQ; uniform float uDimA; uniform vec4 uScrimS; uniform vec4 uScrimP;\n" \
    "uniform vec4 uScrimQ;\n" \
    "float sdrr(vec2 p, vec2 b, float r){ vec2 q=abs(p)-b+vec2(r);\n" \
    "  return length(max(q,0.0))+min(max(q.x,q.y),0.0)-r; }\n" \
    "bool inq(vec2 p, vec4 q){ return p.x>=q.x && p.x<q.z && p.y>=q.y && p.y<q.w; }\n" \
    "vec2 pix(){ return vec2(gl_FragCoord.x, uScreen.y-gl_FragCoord.y); }\n" \
    /* The dim: black at uDimA over its quad. The scrim: a soft rect, black \
     * at uScrimP.z, fading over uScrimP.y either side of its edge. */ \
    "float tint(vec2 p){ float k=1.0;\n" \
    "  if(uDimA>0.0 && inq(p,uDimQ)) k*=1.0-uDimA;\n" \
    "  if(uScrimP.z>0.0 && inq(p,uScrimQ)){ float d=sdrr(p-uScrimS.xy,uScrimS.zw,uScrimP.x);\n" \
    "    k*=1.0-uScrimP.z*(1.0-smoothstep(-uScrimP.y,uScrimP.y,d)); }\n" \
    "  return k; }\n"

static const char *fs_src =
    FS_COMMON
    "in vec2 vUV; in vec4 vCol; in vec2 vLocal; in vec2 vHalf; in vec4 vRM;\n"
    "uniform sampler2D uTex; uniform sampler2D uMask; out vec4 o;\n"
    "vec4 shade(){ int m=int(vRM.y+0.5);\n"
    "  if(m==1) return vCol*texture(uTex,vUV).r;\n"
    /* An icon's coverage, from its own texture so it batches with the rest. */
    "  if(m==5) return vCol*texture(uMask,vUV).r;\n"
    "  float d=sdrr(vLocal,vHalf,vRM.x);\n"
    "  if(m==0) return vCol*clamp(0.5-d,0.0,1.0);\n"
    /* Art: straight-alpha RGBA, premultiplied here, masked to the rounded rect. */
    "  if(m==3){ vec4 t=texture(uTex,vUV); return vec4(t.rgb*t.a,t.a)*vCol*clamp(0.5-d,0.0,1.0); }\n"
    /* A soft-edged fill: full inside, fading over vRM.z either side of the edge. */
    "  if(m==4) return vCol*(1.0-smoothstep(-vRM.z,vRM.z,d));\n"
    "  float w=vRM.z; float ring=clamp(d+0.5,0.0,1.0)*clamp(w-d+0.5,0.0,1.0);\n"
    "  float gl=max(vRM.w,1.0);\n"
    /* Fades fully out by 3 glow widths, where the quad ends. */
    "  float g=(d>w)?exp(-(d-w)/gl)*0.55*(1.0-smoothstep(w+1.5*gl,w+3.0*gl,d)):0.0;\n"
    "  return vCol*max(ring,g); }\n"
    "void main(){ o=shade(); if(uTintOn==1) o.rgb*=tint(pix()); }\n";

/* The base pass: one full-screen triangle, vP the pixel centre (window
 * pixels from the top left). */
static const char *base_vs_src =
    "#version 330 core\n"
    "uniform vec2 uScreen; out vec2 vP;\n"
    "void main(){ vec2 c=vec2(float((gl_VertexID<<1)&2), float(gl_VertexID&2));\n"
    "  vP=vec2(c.x, 1.0-c.y)*uScreen;\n"
    "  gl_Position=vec4(c*2.0-1.0, 0.0, 1.0); }\n";

/* Its fragment shader is generated for each list of layers (a program per
 * list, cached), so a frame with one image pays for one texture fetch and
 * nothing else: no loop, no branch on the kind. Coverage is worked out once
 * per distinct quad and shape (the layers mostly share the canvas). */
static const char *base_fs_head =
    FS_COMMON
    "in vec2 vP; out vec4 o;\n"
    "uniform int uOpaque; uniform vec3 uBg;\n"
    "uniform vec4 uQ[6]; uniform vec4 uS[6]; uniform vec4 uC0[6]; uniform vec4 uC1[6]; uniform vec4 uUV[6];\n"
    "uniform float uLod[6];\n"
    /* Drawn cell by cell (base_emit): where a layer's coverage is the same
     * over the whole cell it comes in uK, else (uExact) it is worked out. */
    "uniform int uExact; uniform float uK[6];\n"
    "uniform sampler2D uImg0; uniform sampler2D uImg1; uniform sampler2D uImg2; uniform sampler2D uImg3;\n"
    /* The quad's coverage of the pixel centre, as the rasteriser and the
     * radius-0 SDF of the quad shader give it: Q the quad's edges, S the
     * shape's. */
    "float cover(vec2 p, vec4 Q, vec4 S){ vec4 e=vec4(p-Q.xy, Q.zw-p);\n"
    "  if(e.x<0.0||e.y<0.0||e.z<=0.0||e.w<=0.0) return 0.0;\n"
    "  vec4 f=vec4(p-S.xy, S.zw-p); vec2 q=-min(f.xy,f.zw);\n"
    "  return clamp(0.5-(length(max(q,0.0))+min(max(q.x,q.y),0.0)),0.0,1.0); }\n"
    "void main(){ vec2 p=vP; vec4 s;\n"
    "  vec4 acc=uOpaque==1 ? vec4(uBg,1.0) : vec4(0.0);\n";

static const char *premix_fs_src =
    "#version 330 core\n"
    "uniform sampler2D uA; uniform sampler2D uB; uniform float uA1; uniform float uA2; out vec4 o;\n"
    "void main(){ ivec2 p=ivec2(gl_FragCoord.xy);\n"
    "  vec4 a=texelFetch(uA,p,0), b=texelFetch(uB,p,0);\n"
    "  vec4 x=vec4(a.rgb*a.a,a.a)*uA1, y=vec4(b.rgb*b.a,b.a)*uA2; vec4 m=y+x*(1.0-y.a);\n"
    /* Stored straight, as the art is. */
    "  o=m.a>0.0 ? vec4(m.rgb/m.a,m.a) : vec4(0.0); }\n";

/* Over the video the tint has to darken what is there too: the
 * destination keeps k times its share. */
static const char *base_fs_tail =
    "  float k=uTintOn==1 ? tint(p) : 1.0;\n"
    "  o=vec4(acc.rgb*k, 1.0-(1.0-acc.a)*k); }\n";

static GLuint compile(GLenum type, const char *src, char **error)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        *error = bs_xasprintf("the UI shader didn't compile: %s", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

/* ---- Program binaries (ticket 27) ----
 * A linked program is kept in <cache>/gl/<key>.bin and loaded with
 * glProgramBinary next time, which skips the driver's compiler. The key
 * hashes both sources with GL_VENDOR, GL_RENDERER and GL_VERSION, so a new
 * driver or GPU makes new files and never loads an old one. A binary the
 * driver refuses is compiled from source and saved again.
 * BIGSCREEN_EXP_PROGRAM_CACHE=0 turns it off.
 *
 * Files are named <set>-<key>.bin (program_cache_rules.h): <set> hashes
 * the driver strings with this build's sources (the fixed programs and
 * the base-pass sources the prewarm lists generate), so a driver update
 * or a build with changed shaders makes a new set. The idle prewarm
 * deletes the files of any other set, and the oldest beyond
 * BS_PROGRAM_CACHE_CAP. */

#define PC_MAGIC 0x42505331u /* "BPS1" */
#define PC_MAX_BYTES (8u << 20)

static struct {
    char *dir; /* NULL = off */
    uint64_t driver;
    uint64_t set;         /* the driver and this build's sources */
    bool pruned;          /* program_cache_prune has run */
    int loaded, compiled; /* this run */
    int saved, unsaved;   /*   of the compiled: kept for next time, or not */
    int refused;          /*   saved ones the driver wouldn't load (compiled again) */
} PC;

static uint64_t sources_hash(uint64_t h);

static uint64_t fnv1a(uint64_t h, const char *s)
{
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++)
        h = (h ^ *p) * 1099511628211ull;
    return (h ^ 0xff) * 1099511628211ull; /* a separator */
}

static char *program_path(const char *vsrc, const char *fsrc)
{
    uint64_t key = fnv1a(fnv1a(PC.driver, vsrc), fsrc);
    char name[48];
    bs_program_file_name(PC.set, key, name, sizeof name);
    return bs_xasprintf("%s/%s", PC.dir, name);
}

void bs_gfx_set_program_cache(const char *cache_dir)
{
    free(PC.dir);
    PC.dir = NULL;
    const char *exp = getenv("BIGSCREEN_EXP_PROGRAM_CACHE");
    if (!cache_dir || (exp && strcmp(exp, "0") == 0))
        return;
    GLint formats = 0;
    if (epoxy_gl_version() >= 41 || epoxy_has_gl_extension("GL_ARB_get_program_binary"))
        glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
    if (formats <= 0) {
        BS_LOG_D("ui", "the driver keeps no program binaries: compiling the UI programs each start");
        return;
    }
    char *dir = bs_path_join(bs_host_fs()->path_style, cache_dir, "gl");
    if (bs_host_fs()->make_dirs(NULL, dir, 0700) != 0) {
        free(dir);
        return;
    }
    PC.dir = dir;
    uint64_t h = 1469598103934665603ull;
    h = fnv1a(h, (const char *)glGetString(GL_VENDOR));
    h = fnv1a(h, (const char *)glGetString(GL_RENDERER));
    PC.driver = fnv1a(h, (const char *)glGetString(GL_VERSION));
    PC.set = sources_hash(PC.driver);
    PC.pruned = false;
}

/* Deletes saved programs of another driver or build, the oldest beyond the
 * cap (program_cache_rules.h), and a killed write's temp files. Once a
 * run, while idle. */
static void program_cache_prune(void)
{
    PC.pruned = true;
    size_t swept = 0; /* DC-16: as the folder's owner, a killed write's temp files */
    if (PC.dir && bs_osfile_sweep_temps(PC.dir, BS_OSFILE_TEMP_STALE_S, &swept) == 0 && swept)
        BS_LOG_I("ui", "UI programs: deleted %zu temp file%s a killed write left", swept, swept == 1 ? "" : "s");
    bs_osfile_entry *list = NULL;
    size_t n = 0;
    if (!PC.dir || bs_osfile_list_files(PC.dir, &list, &n) != 0 || n == 0)
        return;
    bs_program_file *files = bs_xcalloc(n, sizeof *files);
    bool *remove = bs_xcalloc(n, sizeof *remove);
    for (size_t i = 0; i < n; i++)
        files[i] = (bs_program_file){.name = list[i].name, .mtime = list[i].mtime};
    size_t stale = bs_program_cache_stale(files, n, PC.set, BS_PROGRAM_CACHE_CAP, remove);
    size_t removed = 0;
    for (size_t i = 0; i < n; i++) {
        if (!remove[i])
            continue;
        char *path = bs_xasprintf("%s/%s", PC.dir, list[i].name);
        removed += bs_osfile_remove(path) == 0;
        free(path);
    }
    if (stale)
        BS_LOG_I("ui", "UI programs: deleted %zu of %zu saved ones (another driver or build, or over %d)", removed,
                 stale, BS_PROGRAM_CACHE_CAP);
    free(remove);
    free(files);
    bs_osfile_list_free(list, n);
}

/* The program from its saved binary, or 0. */
static GLuint program_load(const char *path)
{
    FILE *f = bs_osfile_open_read(path);
    if (!f)
        return 0;
    uint32_t head[3] = {0};
    void *data = NULL;
    GLuint prog = 0;
    if (fread(head, sizeof head, 1, f) == 1 && head[0] == PC_MAGIC && head[2] > 0 && head[2] <= PC_MAX_BYTES) {
        data = bs_xmalloc(head[2]);
        if (fread(data, 1, head[2], f) == head[2]) {
            prog = glCreateProgram();
            glProgramBinary(prog, (GLenum)head[1], data, (GLsizei)head[2]);
            GLint ok = 0;
            glGetProgramiv(prog, GL_LINK_STATUS, &ok);
            if (!ok) {
                BS_LOG_D("ui", "the driver refused a saved program; compiling it again");
                glDeleteProgram(prog);
                prog = 0;
                PC.refused++;
            }
        }
    }
    free(data);
    fclose(f);
    return prog;
}

/* Every program link() compiles comes here, whenever it is linked: the
 * batch drawer's, the base pass's (the prewarm's and any other layer
 * list, the playback hold's included) and the premix. */
static void program_save(GLuint prog, const char *path)
{
    GLint len = 0;
    glGetProgramiv(prog, GL_PROGRAM_BINARY_LENGTH, &len);
    bool saved = false;
    if (len > 0 && (uint32_t)len <= PC_MAX_BYTES) {
        void *data = bs_xmalloc((size_t)len);
        GLsizei got = 0;
        GLenum format = 0;
        glGetProgramBinary(prog, len, &got, &format, data);
        bs_osfile_replace r;
        if (got > 0 && bs_osfile_replace_begin(&r, path, 0600) == 0) {
            uint32_t head[3] = {PC_MAGIC, (uint32_t)format, (uint32_t)got};
            saved = fwrite(head, sizeof head, 1, r.file) == 1 && fwrite(data, 1, (size_t)got, r.file) == (size_t)got;
            if (saved)
                saved = bs_osfile_replace_commit(&r, false) == 0;
            else
                bs_osfile_replace_abort(&r);
        }
        free(data);
    }
    if (saved)
        PC.saved++;
    else
        PC.unsaved++;
    if (!saved)
        BS_LOG_D("ui", "a program couldn't be saved (binary %d bytes): it is compiled again next start", (int)len);
}

static GLuint link(const char *vsrc, const char *fsrc, char **error)
{
    char *path = PC.dir ? program_path(vsrc, fsrc) : NULL;
    GLuint prog = path ? program_load(path) : 0;
    if (prog) {
        PC.loaded++;
        free(path);
        return prog;
    }
    GLuint vs = compile(GL_VERTEX_SHADER, vsrc, error);
    GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, fsrc, error) : 0;
    if (!fs) {
        if (vs)
            glDeleteShader(vs);
        free(path);
        return 0;
    }
    prog = glCreateProgram();
    if (path)
        glProgramParameteri(prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        *error = bs_xstrdup("the UI shader didn't link");
        glDeleteProgram(prog);
        free(path);
        return 0;
    }
    PC.compiled++;
    if (path)
        program_save(prog, path);
    free(path);
    return prog;
}

static void tint_locations(GLuint prog, GLint loc[6])
{
    static const char *const names[6] = {"uTintOn", "uDimQ", "uDimA", "uScrimS", "uScrimP", "uScrimQ"};
    for (int i = 0; i < 6; i++)
        loc[i] = glGetUniformLocation(prog, names[i]);
}

/* The premix program, linked on first use (or by bs_gfx_prewarm): only
 * a cross-fade needs it, so the first frame doesn't wait for it. */
static bool premix_ready(void)
{
    if (M.prog || M.failed)
        return M.prog != 0;
    char *error = NULL;
    M.prog = link(base_vs_src, premix_fs_src, &error);
    if (!M.prog) {
        BS_LOG_E("ui", "%s; cross-fades mix in the base pass instead", error);
        free(error);
        M.failed = true;
        return false;
    }
    glUseProgram(M.prog);
    glUniform1i(glGetUniformLocation(M.prog, "uA"), 1);
    glUniform1i(glGetUniformLocation(M.prog, "uB"), 2);
    M.a1 = glGetUniformLocation(M.prog, "uA1");
    M.a2 = glGetUniformLocation(M.prog, "uA2");
    glUseProgram(G.prog);
    return true;
}

bool bs_gfx_init(char **error)
{
    double t0 = bs_mono_ms();
    G.prog = link(vs_src, fs_src, error);
    if (!G.prog)
        return false;
    double linked = bs_mono_ms() - t0;
    glUseProgram(G.prog);
    glUniform1i(glGetUniformLocation(G.prog, "uTex"), 0);
    glUniform1i(glGetUniformLocation(G.prog, "uMask"), 1);
    G.u_screen = glGetUniformLocation(G.prog, "uScreen");
    tint_locations(G.prog, G.u_tint);

    glGenVertexArrays(1, &G.vao);
    glBindVertexArray(G.vao);
    glGenBuffers(1, &G.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, G.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof G.verts, NULL, GL_STREAM_DRAW);
    GLsizei st = sizeof(vtx);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, x));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, u));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, r));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, lx));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, st, (void *)offsetof(vtx, rad));
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    G.alpha = 1;
    BS_LOG_I("ui", "the batch drawer's program %s in %.1f ms, its buffers in %.1f ms",
             PC.loaded ? "loaded from its saved binary" : "compiled", linked, bs_mono_ms() - t0 - linked);
    bs_cold_mark(BS_COLD_SHADERS);
    return true;
}

static void occlusion_log(void);

void bs_gfx_shutdown(void)
{
    bs_icons_release();
    occlusion_log();
    if (G.frames)
        BS_LOG_I("ui", "draw calls: %.1f a frame on average, %ld at most, over %ld frames", (double)G.draws / (double)G.frames,
                 G.draws_max, G.frames);
    if (G.vbo)
        glDeleteBuffers(1, &G.vbo);
    if (G.vao)
        glDeleteVertexArrays(1, &G.vao);
    if (G.prog)
        glDeleteProgram(G.prog);
    for (int i = 0; i < BP.count; i++)
        glDeleteProgram(BP.p[i].prog);
    if (M.prog)
        glDeleteProgram(M.prog);
    if (PC.dir) {
        /* Compiled ones were first linked this run (with this driver and
         * build), or refused; each is saved, so the next start loads it. */
        char compiled[96] = "";
        if (PC.compiled)
            snprintf(compiled, sizeof compiled, " (%d saved for next time%s%s)", PC.saved,
                     PC.unsaved ? ", the rest couldn't be" : "",
                     PC.refused ? "; some replace saved ones the driver refused" : "");
        BS_LOG_I("ui", "UI programs: %d from saved binaries, %d compiled%s", PC.loaded, PC.compiled, compiled);
    }
    free(PC.dir);
    memset(&PC, 0, sizeof PC);
    if (M.fbo)
        glDeleteFramebuffers(1, &M.fbo);
    if (M.tex)
        glDeleteTextures(1, &M.tex);
    memset(&M, 0, sizeof M);
    BP.count = 0;
    G.vbo = G.vao = G.prog = 0;
    G.mask = 0;
    G.masked = false;
}

static void base_emit(void);
static void batch_end(void);
static void set_tint_uniforms(const GLint *loc);
static void bleed(bs_rect r, float margin, float out[4]);

/* ---- Deferred frames: the base pass leaves out what opaque art covers
 * (ticket 42, BIGSCREEN_EXP_OCCLUDE=1; off by default) ----
 * Once the base pass has its layers and something else is drawn, the rest
 * of the frame's batches are recorded instead of drawn, with the state each
 * needs (textures, scissor, tint, blending). Opaque art (bs_gfx_image_opaque
 * at full alpha) adds the pixels it will cover to a list. At the frame's
 * end (or a public bs_gfx_flush, the atlas's rewrite) the base pass is drawn
 * with those pixels left out (more cells: draw_cells), then the batches are
 * replayed from one vertex buffer upload. The picture is the same: opaque
 * art's pixels never depended on what was beneath. (The window has no
 * depth buffer, so the cut is by scissor.) */
#define CMD_MAX 512
#define OCC_MAX 96

typedef struct tint_state {
    bool on;
    float dim_quad[4], dim_a, scrim_shape[4], scrim_p[4], scrim_quad[4];
} tint_state;

typedef struct cmd {
    int first, count;
    GLuint tex, mask; /* mask 0 = none */
    bool clip, noblend;
    int sc[4];  /* the scissor, GL's (x, y from the bottom, w, h) */
    int tint;   /* index into D.tints */
    int layer;
} cmd;

static struct {
    int on;       /* -1 = not looked at yet */
    bool deferring;
    cmd c[CMD_MAX];
    int n;
    tint_state tints[CMD_MAX];
    int ntints;
    int sc[4]; /* the current clip's scissor while deferring */
    tint_state base_tint; /* the tint when the base pass closed */
    int occ[OCC_MAX][4]; /* x0, y0, x1, y1, window pixels from the top left */
    int nocc;
    long frames, occluded_px; /* for the exit log */
} D = {.on = -1};

/* BIGSCREEN_EXP_OPAQUE_ART=1 (ticket 42, off by default): opaque art's
 * inside (all but its rounded corners' squares) is drawn with blending off
 * as its own batch, the same pixels without reading the framebuffer. */
static int opaque_art = -1;

static bool exp_on(const char *name)
{
    const char *e = getenv(name);
    return e && strcmp(e, "1") == 0;
}

static void occlusion_log(void)
{
    if (D.frames)
        BS_LOG_I("ui", "BIGSCREEN_EXP_OCCLUDE: %ld frames deferred, the base pass left out %.2f Mpixels a frame on average",
                 D.frames, (double)D.occluded_px / 1e6 / (double)D.frames);
}

static bool occlude_on(void)
{
    if (D.on < 0) {
        D.on = 0;
        if (exp_on("BIGSCREEN_EXP_OCCLUDE")) {
            D.on = 1;
            BS_LOG_I("ui", "BIGSCREEN_EXP_OCCLUDE: the base pass leaves out what opaque art covers");
        }
    }
    return D.on > 0;
}

static void tint_from(tint_state *t)
{
    memset(t, 0, sizeof *t); /* padding too: tints are compared with memcmp */
    t->on = T.on;
    memcpy(t->dim_quad, T.dim_quad, sizeof t->dim_quad);
    t->dim_a = T.dim_a;
    memcpy(t->scrim_shape, T.scrim_shape, sizeof t->scrim_shape);
    memcpy(t->scrim_p, T.scrim_p, sizeof t->scrim_p);
    memcpy(t->scrim_quad, T.scrim_quad, sizeof t->scrim_quad);
}

static void tint_to(const tint_state *t)
{
    T.on = t->on;
    memcpy(T.dim_quad, t->dim_quad, sizeof T.dim_quad);
    T.dim_a = t->dim_a;
    memcpy(T.scrim_shape, t->scrim_shape, sizeof T.scrim_shape);
    memcpy(T.scrim_p, t->scrim_p, sizeof T.scrim_p);
    memcpy(T.scrim_quad, t->scrim_quad, sizeof T.scrim_quad);
}

static void resolve(void);

static void record_batch(void)
{
    tint_state t;
    tint_from(&t);
    if (D.ntints == 0 || memcmp(&D.tints[D.ntints - 1], &t, sizeof t) != 0)
        D.tints[D.ntints++] = t;
    cmd *c = &D.c[D.n++];
    *c = (cmd){.first = G.nb, .count = G.nv - G.nb, .tex = G.bound, .mask = G.masked ? G.mask : 0, .clip = G.clip,
               .noblend = G.noblend, .tint = D.ntints - 1,
               .layer = P.queued < 0 ? BS_GFX_LAYER_CARDS : P.queued};
    memcpy(c->sc, D.sc, sizeof c->sc);
    G.masked = false;
    G.noblend = false;
    G.nb = G.nv;
    if (D.n == CMD_MAX || D.ntints == CMD_MAX)
        resolve(); /* not expected: draws what is recorded, and goes on undeferred */
}

/* Draws the base pass (occluded) and the recorded batches; the rest of
 * the frame is drawn as it comes. */
static void resolve(void)
{
    D.deferring = false;
    tint_state now;
    tint_from(&now);
    tint_to(&D.base_tint);
    base_emit();
    tint_to(&now);
    if (G.nv) {
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(vtx) * (size_t)G.nv), G.verts, GL_STREAM_DRAW);
        int tint = -1;
        bool clip = false;
        for (int i = 0; i < D.n; i++) {
            const cmd *c = &D.c[i];
            if (c->clip) {
                glEnable(GL_SCISSOR_TEST);
                glScissor(c->sc[0], c->sc[1], c->sc[2], c->sc[3]);
            } else if (clip) {
                glDisable(GL_SCISSOR_TEST);
            }
            clip = c->clip;
            if (c->tint != tint) {
                tint = c->tint;
                tint_state cur;
                tint_from(&cur);
                tint_to(&D.tints[tint]);
                set_tint_uniforms(G.u_tint);
                tint_to(&cur);
            }
            if (c->mask) {
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, c->mask);
            }
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, c->tex);
            if (c->noblend)
                glDisable(GL_BLEND);
            glDrawArrays(GL_TRIANGLES, c->first, c->count);
            if (c->noblend)
                glEnable(GL_BLEND);
            G.frame_draws++;
            if (P.on)
                prof_mark(c->layer);
        }
        /* Back to the state now. */
        set_tint_uniforms(G.u_tint);
        if (G.clip) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(D.sc[0], D.sc[1], D.sc[2], D.sc[3]);
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
    }
    D.n = D.ntints = 0;
    D.nocc = 0;
    G.nv = G.nb = 0;
}

/* Where the base pass would be drawn now: deferred, if it has layers and
 * occlusion is on, else drawn. */
static void base_close(void)
{
    if (B.pending && B.opaque && B.n > 0 && occlude_on()) {
        B.pending = false;
        D.deferring = true;
        D.frames++;
        tint_from(&D.base_tint);
        return;
    }
    if (B.pending)
        base_emit();
}

/* Pixels opaque art will cover: [x0, x1) x [y0, y1) whose centres are a
 * pixel or more inside, within the clip. */
static void add_occluder(float x0, float y0, float x1, float y1)
{
    if (!D.deferring || D.nocc == OCC_MAX)
        return;
    int a = (int)ceilf(x0) + 1, b = (int)ceilf(y0) + 1, c = (int)floorf(x1) - 1, d = (int)floorf(y1) - 1;
    if (G.clip) { /* D.sc is bottom-up */
        int cx0 = D.sc[0], cx1 = D.sc[0] + D.sc[2], cy0 = G.fb_h - (D.sc[1] + D.sc[3]), cy1 = G.fb_h - D.sc[1];
        a = a > cx0 ? a : cx0, c = c < cx1 ? c : cx1, b = b > cy0 ? b : cy0, d = d < cy1 ? d : cy1;
    }
    if (c - a < 16 || d - b < 16)
        return;
    int *o = D.occ[D.nocc++];
    o[0] = a, o[1] = b, o[2] = c, o[3] = d;
}

static void batch_end(void)
{
    if (B.pending)
        base_close();
    if (G.nv == G.nb)
        return;
    if (D.deferring) {
        record_batch();
        return;
    }
    if (G.masked) {
        /* Bound each time: the base pass uses unit 1 too. */
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, G.mask);
        G.masked = false;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, G.bound);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(vtx) * (size_t)G.nv), G.verts, GL_STREAM_DRAW);
    if (G.noblend)
        glDisable(GL_BLEND);
    glDrawArrays(GL_TRIANGLES, 0, G.nv);
    if (G.noblend)
        glEnable(GL_BLEND);
    G.noblend = false;
    G.frame_draws++;
    G.nv = G.nb = 0;
    if (P.on)
        prof_mark(P.queued < 0 ? BS_GFX_LAYER_CARDS : P.queued);
}

void bs_gfx_flush(void)
{
    batch_end();
    if (D.deferring)
        resolve();
}

static void prof_tag(int auto_layer)
{
    if (!P.on)
        return;
    int l = P.forced >= 0 ? P.forced : P.level < 2 ? prof_coarse(auto_layer) : auto_layer;
    if (l != P.queued) {
        batch_end();
        P.queued = l;
    }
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

static void begin(int fb_w, int fb_h, bs_view view)
{
    G.fb_w = fb_w;
    G.fb_h = fb_h;
    G.view = view;
    G.alpha = 1;
    G.nv = 0;
    glUseProgram(G.prog);
    glBindVertexArray(G.vao);
    glBindBuffer(GL_ARRAY_BUFFER, G.vbo);
    glUniform2f(G.u_screen, (float)fb_w, (float)fb_h);
    glViewport(0, 0, fb_w, fb_h);
    glDisable(GL_SCISSOR_TEST);
    /* libmpv's render may have left other state behind. */
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glActiveTexture(GL_TEXTURE0);
    P.queued = -1;
    P.forced = -1;
    prof_mark(BS_GFX_LAYER_UPLOAD); /* since the frame began: the art uploads */
    B.pending = true;
    B.n = B.images = 0;
    O.on = false;
    G.clip = false;
    T.on = false;
    set_tint_uniforms(G.u_tint);
}

void bs_gfx_begin(int fb_w, int fb_h, bs_view view, bs_color clear)
{
    begin(fb_w, fb_h, view);
    B.opaque = true;
    B.bg[0] = clear.r, B.bg[1] = clear.g, B.bg[2] = clear.b;
}

void bs_gfx_begin_over(int fb_w, int fb_h, bs_view view)
{
    begin(fb_w, fb_h, view);
    B.opaque = false;
}

static void set_tint_uniforms(const GLint *loc)
{
    glUniform1i(loc[0], T.on);
    glUniform4fv(loc[1], 1, T.dim_quad);
    glUniform1f(loc[2], T.on ? T.dim_a : 0);
    glUniform4fv(loc[3], 1, T.scrim_shape);
    float p[4] = {T.scrim_p[0], T.scrim_p[1], T.on ? T.scrim_p[2] : 0, 0};
    glUniform4fv(loc[4], 1, p);
    glUniform4fv(loc[5], 1, T.scrim_quad);
}

static void append(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void append(char *buf, size_t size, const char *fmt, ...)
{
    size_t len = strlen(buf);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf + len, size - len, fmt, ap);
    va_end(ap);
}

/* The fragment shader for a layer list. */
static void base_source(char *src, size_t size, const int *kinds, const int *units, const int *rects,
                        const bool *lods, int n, int nrects)
{
    snprintf(src, size, "%s", base_fs_head);
    for (int r = 0; r < nrects; r++)
        append(src, size, "  float c%d=uExact==1 ? cover(p,uQ[%d],uS[%d]) : uK[%d];\n", r, r, r, r);
    /* A measurement only (ticket 42): the images not fetched, a flat grey
     * instead, to tell the fetch's cost from the writes'. Not for use. */
    const char *flat = getenv("BIGSCREEN_EXP_DIAG_BASE_FLAT");
    bool no_fetch = flat && strcmp(flat, "1") == 0;
    for (int i = 0; i < n; i++) {
        append(src, size, "  if(uExact==1 || uK[%d]>0.0){\n", rects[i]);
        if (kinds[i] == 2 && no_fetch)
            append(src, size, "  { s=vec4(0.2,0.2,0.2,1.0)*uC0[%d]*c%d; }\n", i, rects[i]);
        else if (kinds[i] == 2 && lods[i])
            append(src, size,
                   "  { vec4 t=textureLod(uImg%d,p*uUV[%d].xy+uUV[%d].zw,uLod[%d]); s=vec4(t.rgb*t.a,t.a)*uC0[%d]*c%d; }\n",
                   units[i], i, i, i, i, rects[i]);
        else if (kinds[i] == 2)
            append(src, size,
                   "  { vec4 t=texture(uImg%d,p*uUV[%d].xy+uUV[%d].zw); s=vec4(t.rgb*t.a,t.a)*uC0[%d]*c%d; }\n",
                   units[i], i, i, i, rects[i]);
        else /* clamped: a full-bleed gradient keeps its end colours past its span */
            append(src, size, "  s=mix(uC0[%d],uC1[%d],clamp(p.%c*uUV[%d].%c+uUV[%d].%c,0.0,1.0))*c%d;\n", i, i,
                   kinds[i] == 0 ? 'x' : 'y', i, kinds[i] == 0 ? 'x' : 'y', i, kinds[i] == 0 ? 'z' : 'w', rects[i]);
        append(src, size, "  acc=s+acc*(1.0-s.a); }\n");
    }
    append(src, size, "%s", base_fs_tail);
}

static const base_prog *base_program(const char *sig, const int *kinds, const int *units, const int *rects,
                                     const bool *lods, int n, int nrects)
{
    for (int i = 0; i < BP.count; i++)
        if (strcmp(BP.p[i].sig, sig) == 0)
            return &BP.p[i];
    for (int i = 0; i < BP.nfailed; i++)
        if (strcmp(BP.failed[i], sig) == 0)
            return NULL;
    char src[8192];
    base_source(src, sizeof src, kinds, units, rects, lods, n, nrects);
    char *error = NULL;
    double t0 = bs_mono_ms();
    GLuint prog = link(base_vs_src, src, &error);
    BS_LOG_D("ui", "base program \"%s\" linked in %.1f ms", sig, bs_mono_ms() - t0);
    if (!prog) {
        BS_LOG_E("ui", "base program \"%s\": %s; its layers are drawn as quads from now on", sig, error);
        free(error);
        /* Remembered (UR-17); past BASE_FAILED the last slot is reused. */
        int f = BP.nfailed < BASE_FAILED ? BP.nfailed++ : BASE_FAILED - 1;
        snprintf(BP.failed[f], sizeof BP.failed[f], "%s", sig);
        return NULL;
    }
    base_prog *bp;
    if (BP.count < BASE_PROGS) {
        bp = &BP.p[BP.count++];
    } else { /* many lists: start over (not expected) */
        bp = &BP.p[BASE_PROGS - 1];
        glDeleteProgram(bp->prog);
    }
    snprintf(bp->sig, sizeof bp->sig, "%s", sig);
    bp->prog = prog;
    glUseProgram(prog);
    static const char *const units_n[BASE_IMAGES] = {"uImg0", "uImg1", "uImg2", "uImg3"};
    for (int i = 0; i < BASE_IMAGES; i++)
        glUniform1i(glGetUniformLocation(prog, units_n[i]), 1 + i);
    bp->screen = glGetUniformLocation(prog, "uScreen");
    bp->opaque = glGetUniformLocation(prog, "uOpaque");
    bp->bg = glGetUniformLocation(prog, "uBg");
    bp->q = glGetUniformLocation(prog, "uQ");
    bp->sh = glGetUniformLocation(prog, "uS");
    bp->c0 = glGetUniformLocation(prog, "uC0");
    bp->c1 = glGetUniformLocation(prog, "uC1");
    bp->uv = glGetUniformLocation(prog, "uUV");
    bp->lod = glGetUniformLocation(prog, "uLod");
    bp->exact = glGetUniformLocation(prog, "uExact");
    bp->k = glGetUniformLocation(prog, "uK");
    tint_locations(prog, bp->tint);
    return bp;
}

/* The layer lists the browse screens and the playback hold draw (the
 * backdrop alone, a cross-fade, the stand-in and fades to or from it, the
 * tint alone, the hold's black and dim over the video), linked ahead of
 * need (bs_gfx_prewarm) so the first cross-fade doesn't stall on the
 * compiler: 5 ms warm, 46 ms with a cold shader cache on the dev box. */
static const char *const prewarm_sigs[] = {
    "i0r0", "i0r0i1r0", "", "b0r0", "i0r0b1r1", "b0r0i1r1",
};
static int prewarmed;

/* A signature back into its layer list (base_emit writes them); false if
 * it isn't one. */
static bool sig_parse(const char *sig, int *kinds, int *units, int *rects, bool *lods, int *n, int *nrects)
{
    *n = *nrects = 0;
    for (const char *c = sig; *c;) {
        if (*n == BASE_MAX)
            return false;
        int i = *n;
        if ((c[0] == 'i' || c[0] == 'b') && c[1] >= '0' && c[1] < '0' + BASE_IMAGES && c[2] == 'r') {
            kinds[i] = 2, units[i] = c[1] - '0', lods[i] = c[0] == 'b';
            c += 3;
        } else if ((c[0] == 'h' || c[0] == 'v') && c[1] == 'r') {
            kinds[i] = c[0] == 'h' ? 0 : 1, units[i] = 0, lods[i] = false;
            c += 2;
        } else {
            return false;
        }
        if (*c < '0' || *c >= '0' + BASE_MAX)
            return false;
        rects[i] = *c++ - '0';
        if (rects[i] > *nrects)
            return false; /* rects are numbered in order of first use */
        if (rects[i] == *nrects)
            (*nrects)++;
        (*n)++;
    }
    return true;
}

/* This build's sources, for the program cache's set: the fixed programs,
 * and the base-pass sources of the prewarm lists plus gradients, so a
 * change to the generator changes the set too. */
static uint64_t sources_hash(uint64_t h)
{
    h = fnv1a(fnv1a(fnv1a(fnv1a(h, vs_src), fs_src), base_vs_src), premix_fs_src);
    int n_sigs = (int)(sizeof prewarm_sigs / sizeof *prewarm_sigs);
    for (int i = 0; i <= n_sigs; i++) {
        const char *sig = i < n_sigs ? prewarm_sigs[i] : "hr0vr1i0r0";
        int kinds[BASE_MAX], units[BASE_MAX], rects[BASE_MAX], n, nr;
        bool lods[BASE_MAX];
        if (!sig_parse(sig, kinds, units, rects, lods, &n, &nr))
            continue;
        char src[8192];
        base_source(src, sizeof src, kinds, units, rects, lods, n, nr);
        h = fnv1a(h, src);
    }
    return h;
}

bool bs_gfx_prewarm(void)
{
    if (PC.dir && !PC.pruned) {
        program_cache_prune();
        return true;
    }
    const char *exp = getenv("BIGSCREEN_EXP_PREWARM");
    if (exp && strcmp(exp, "0") == 0)
        return false;
    int n_sigs = (int)(sizeof prewarm_sigs / sizeof *prewarm_sigs);
    if (!M.prog && !M.failed) {
        premix_ready();
        return true;
    }
    while (prewarmed < n_sigs) {
        const char *sig = prewarm_sigs[prewarmed++];
        bool have = false;
        for (int i = 0; i < BP.count; i++)
            have = have || strcmp(BP.p[i].sig, sig) == 0;
        int kinds[BASE_MAX], units[BASE_MAX], rects[BASE_MAX], n, nr;
        bool lods[BASE_MAX];
        if (have || !sig_parse(sig, kinds, units, rects, lods, &n, &nr))
            continue;
        base_program(sig, kinds, units, rects, lods, n, nr);
        glUseProgram(G.prog);
        break; /* one a call */
    }
    return prewarmed < n_sigs;
}

/* How much bigger than the images the quad must be for premix to pay
 * (O6): the mix pass reads two texels and writes one per texel, which the
 * full-screen pass then saves one fetch per pixel. At 1:1 (a 1080p window
 * over 1920x1080 art, the PC) that is a loss; at 4K over the same art the
 * quad is 4x. BIGSCREEN_EXP_PREMIX_MIN overrides (1 = as before O6). */
static float premix_min_area(void)
{
    static float min = -1;
    if (min < 0) {
        const char *e = getenv("BIGSCREEN_EXP_PREMIX_MIN");
        min = e && e[0] ? (float)atof(e) : 1.5f;
    }
    return min;
}

/* Two images in a row over the same quad (a cross-fade), the same size and
 * magnified (so only level 0 is sampled) well past their size: mixed into
 * M at that size, they become one layer. Bilinear filtering is linear, so
 * filtering the mix is mixing the filtered images: the same picture,
 * rounded to 8 bits once more. Then the texture units are handed out
 * again. */
static void premix(void)
{
    for (int i = 0; i + 1 < B.n; i++) {
        base_layer *a = &B.l[i], *b = &B.l[i + 1];
        /* Only plain images: the mix is at level 0 and keeps only opacity. */
        if (a->kind != 2 || b->kind != 2 || memcmp(a->quad, b->quad, sizeof a->quad) != 0 ||
            memcmp(a->sdf, b->sdf, sizeof a->sdf) != 0 || a->lod > 0 || b->lod > 0 || a->c0[0] != a->c0[3] ||
            b->c0[0] != b->c0[3])
            continue;
        int aw = a->tw, ah = a->th;
        float qw = a->quad[2] - a->quad[0], qh = a->quad[3] - a->quad[1];
        if (aw != b->tw || ah != b->th || aw <= 0 || ah <= 0 || qw < (float)aw || qh < (float)ah ||
            qw * qh < premix_min_area() * (float)aw * (float)ah)
            continue;
        if (!premix_ready())
            continue;
        if (!M.fbo)
            glGenFramebuffers(1, &M.fbo);
        if (!M.tex || M.w != aw || M.h != ah) {
            if (M.tex)
                glDeleteTextures(1, &M.tex);
            glGenTextures(1, &M.tex);
            glBindTexture(GL_TEXTURE_2D, M.tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, aw, ah, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, M.fbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, M.tex, 0);
            M.w = aw, M.h = ah;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, M.fbo);
        glViewport(0, 0, aw, ah);
        glUseProgram(M.prog);
        glUniform1f(M.a1, a->c0[3]);
        glUniform1f(M.a2, b->c0[3]);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, a->tex);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, b->tex);
        glActiveTexture(GL_TEXTURE0);
        glDisable(GL_BLEND);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glEnable(GL_BLEND);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, G.fb_w, G.fb_h);
        glUseProgram(G.prog);
        prof_mark(BS_GFX_LAYER_PREMIX);
        /* One layer at full strength: the opacities are in M. */
        a->tex = M.tex;
        a->c0[0] = a->c0[1] = a->c0[2] = a->c0[3] = 1;
        for (int j = i + 1; j + 1 < B.n; j++)
            B.l[j] = B.l[j + 1];
        B.n--;
        break; /* at most one cross-fade */
    }
    B.images = 0;
    for (int i = 0; i < B.n; i++) {
        if (B.l[i].kind != 2)
            continue;
        int u = 0;
        while (u < B.images && B.tex[u] != B.l[i].tex)
            u++;
        if (u == B.images)
            B.tex[B.images++] = B.l[i].tex;
        B.l[i].unit = u;
    }
}

/* Pixel columns (or rows) [*in0, *in1) are fully covered by a quad edge
 * pair q0..q1 with shape edges s0..s1, and outside [*out0, *out1) nothing
 * is; conservative by a pixel. */
static void cover_span(float q0, float q1, float s0, float s1, int size, int *in0, int *in1, int *out0, int *out1)
{
    float a = q0 > s0 + 0.5f ? q0 : s0 + 0.5f, b = q1 < s1 - 0.5f ? q1 : s1 - 0.5f;
    *in0 = (int)ceilf(a - 0.5f) + 1;
    *in1 = (int)floorf(b - 0.5f) - 1;
    *out0 = (int)floorf(q0 - 0.5f) - 1;
    *out1 = (int)ceilf(q1 - 0.5f) + 2;
    int *v[4] = {in0, in1, out0, out1};
    for (int i = 0; i < 4; i++)
        *v[i] = *v[i] < 0 ? 0 : *v[i] > size ? size : *v[i];
    if (*in1 < *in0)
        *in1 = *in0;
}

static int add_cut(int *cuts, int n, int c)
{
    for (int i = 0; i < n; i++)
        if (cuts[i] == c)
            return n;
    cuts[n] = c;
    return n + 1;
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

/* The base pass, cell by cell: the screen cut at every edge where some
 * layer's coverage changes, so the coverage is worked out per pixel only in
 * the thin bands along the layers' edges, and is a constant elsewhere. */
static void draw_cells(const base_prog *bp, float q[][4], float sh[][4], int nr, int layer)
{
    int in[BASE_MAX][4], out[BASE_MAX][4]; /* x0, x1, y0, y1 */
    int xs[4 * BASE_MAX + 4 + 2 * OCC_MAX], ys[4 * BASE_MAX + 4 + 2 * OCC_MAX], nx = 0, ny = 0;
    nx = add_cut(xs, nx, 0);
    nx = add_cut(xs, nx, G.fb_w);
    ny = add_cut(ys, ny, 0);
    ny = add_cut(ys, ny, G.fb_h);
    for (int r = 0; r < nr; r++) {
        cover_span(q[r][0], q[r][2], sh[r][0], sh[r][2], G.fb_w, &in[r][0], &in[r][1], &out[r][0], &out[r][1]);
        cover_span(q[r][1], q[r][3], sh[r][1], sh[r][3], G.fb_h, &in[r][2], &in[r][3], &out[r][2], &out[r][3]);
        nx = add_cut(xs, nx, in[r][0]);
        nx = add_cut(xs, nx, in[r][1]);
        nx = add_cut(xs, nx, out[r][0]);
        nx = add_cut(xs, nx, out[r][1]);
        ny = add_cut(ys, ny, in[r][2]);
        ny = add_cut(ys, ny, in[r][3]);
        ny = add_cut(ys, ny, out[r][2]);
        ny = add_cut(ys, ny, out[r][3]);
    }
    if (O.on) {
        nx = add_cut(xs, nx, O.x0);
        nx = add_cut(xs, nx, O.x1);
        ny = add_cut(ys, ny, O.y0);
        ny = add_cut(ys, ny, O.y1);
    }
    /* Ticket 42's occluders: opaque art drawn later this frame. */
    for (int o = 0; o < D.nocc; o++) {
        nx = add_cut(xs, nx, D.occ[o][0]);
        nx = add_cut(xs, nx, D.occ[o][2]);
        ny = add_cut(ys, ny, D.occ[o][1]);
        ny = add_cut(ys, ny, D.occ[o][3]);
    }
    qsort(xs, (size_t)nx, sizeof *xs, cmp_int);
    qsort(ys, (size_t)ny, sizeof *ys, cmp_int);
    glEnable(GL_SCISSOR_TEST);
    for (int j = 0; j + 1 < ny; j++) {
        int y0 = ys[j], y1 = ys[j + 1];
        if (y1 <= y0)
            continue;
        /* With occluders, neighbouring cells alike are drawn as one run. */
        int run0 = -1, run1 = -1;
        bool run_exact = false;
        float run_k[BASE_MAX];
        for (int i = 0; i + 1 < nx + 1; i++) {
            bool last = i + 1 >= nx;
            int x0 = last ? 0 : xs[i], x1 = last ? 0 : xs[i + 1];
            bool skip = last || x1 <= x0;
            if (!skip && O.on && x0 >= O.x0 && x1 <= O.x1 && y0 >= O.y0 && y1 <= O.y1)
                skip = true; /* drawn over opaquely later */
            for (int o = 0; !skip && o < D.nocc; o++) {
                const int *c = D.occ[o];
                skip = x0 >= c[0] && x1 <= c[2] && y0 >= c[1] && y1 <= c[3];
                if (skip)
                    D.occluded_px += (long)(x1 - x0) * (y1 - y0);
            }
            float k[BASE_MAX];
            bool exact = false;
            for (int r = 0; !skip && r < nr; r++) {
                bool inside = x0 >= in[r][0] && x1 <= in[r][1] && y0 >= in[r][2] && y1 <= in[r][3];
                bool outside = x1 <= out[r][0] || x0 >= out[r][1] || y1 <= out[r][2] || y0 >= out[r][3];
                k[r] = inside ? 1.0f : 0.0f;
                if (!inside && !outside)
                    exact = true;
            }
            if (!skip && D.nocc && run0 >= 0 && run1 == x0 && exact == run_exact &&
                (nr == 0 || memcmp(k, run_k, sizeof(float) * (size_t)nr) == 0)) {
                run1 = x1; /* the run goes on */
                continue;
            }
            if (run0 >= 0) { /* draw the run so far */
                glUniform1i(bp->exact, run_exact);
                if (nr)
                    glUniform1fv(bp->k, nr, run_k);
                glScissor(run0, G.fb_h - y1, run1 - run0, y1 - y0); /* GL's origin is bottom-left */
                glDrawArrays(GL_TRIANGLES, 0, 3);
                G.frame_draws++;
                if (P.on)
                    prof_mark(run_exact ? BS_GFX_LAYER_BASE_EDGE : layer);
                run0 = -1;
            }
            if (skip)
                continue;
            run0 = x0, run1 = x1, run_exact = exact;
            memcpy(run_k, k, sizeof k);
        }
    }
    glDisable(GL_SCISSOR_TEST);
}

/* A quad's six vertices, its colours premultiplied: `second` (the right
 * or lower edge's) runs across when horizontal, else down. */
static void quad_verts(vtx out[6], const float q[4], const float sdf[4], const float uv[4], const float *first,
                       const float *second, bool horizontal, int mode)
{
    vtx c[4];
    for (int i = 0; i < 4; i++) {
        bool right = i == 1 || i == 2, low = i >= 2;
        const float *col = (horizontal ? right : low) ? second : first;
        c[i] = (vtx){.x = right ? q[2] : q[0], .y = low ? q[3] : q[1], .u = right ? uv[2] : uv[0],
                     .v = low ? uv[3] : uv[1], .r = col[0], .g = col[1], .b = col[2], .a = col[3],
                     .hx = sdf[2], .hy = sdf[3], .mode = (float)mode};
        c[i].lx = c[i].x - sdf[0];
        c[i].ly = c[i].y - sdf[1];
    }
    out[0] = c[0], out[1] = c[1], out[2] = c[2], out[3] = c[0], out[4] = c[2], out[5] = c[3];
}

/* The base pass without its program (it didn't link, UR-17): glClear,
 * then each layer as the quads it would otherwise have been, blended in
 * order. A backdrop's blur (lod) is not applied, and over the video the
 * tint darkens only the layers, not the video. Drawn from its own
 * vertices: a deferred frame's batches are still in G.verts. */
static void base_fallback(void)
{
    if (B.opaque) {
        glClearColor(B.bg[0], B.bg[1], B.bg[2], 1);
        glClear(GL_COLOR_BUFFER_BIT);
        prof_mark(BS_GFX_LAYER_CLEAR);
    }
    glUseProgram(G.prog);
    set_tint_uniforms(G.u_tint);
    glActiveTexture(GL_TEXTURE0);
    for (int i = 0; i < B.n; i++) {
        const base_layer *l = &B.l[i];
        vtx v[18];
        int nv = 0;
        if (l->kind == 2) { /* the image over its span, cut to the quad */
            float sx = l->span[2] - l->span[0], sy = l->span[3] - l->span[1];
            float uv[4] = {(l->quad[0] - l->span[0]) / sx, (l->quad[1] - l->span[1]) / sy,
                           (l->quad[2] - l->span[0]) / sx, (l->quad[3] - l->span[1]) / sy};
            quad_verts(v, l->quad, l->sdf, uv, l->c0, l->c0, false, MODE_IMAGE);
            nv = 6;
            glBindTexture(GL_TEXTURE_2D, l->tex);
        } else { /* a gradient over its span, its end colours held either side (push_gradient) */
            bool across = l->kind == 0;
            int a = across ? 0 : 1;
            float cuts[4] = {l->quad[a], l->span[a], l->span[a + 2], l->quad[a + 2]};
            static const float none[4] = {0, 0, 0, 0};
            for (int k = 0; k < 3; k++) {
                float p0 = cuts[k] > l->quad[a] ? cuts[k] : l->quad[a];
                float p1 = cuts[k + 1] < l->quad[a + 2] ? cuts[k + 1] : l->quad[a + 2];
                if (p1 <= p0)
                    continue;
                float q[4] = {l->quad[0], l->quad[1], l->quad[2], l->quad[3]};
                q[a] = p0, q[a + 2] = p1;
                float e0[4], e1[4], span = cuts[2] - cuts[1];
                for (int c = 0; c < 4; c++) { /* the colour at p0 and p1 */
                    float t0 = span > 0 ? (p0 - cuts[1]) / span : 0, t1 = span > 0 ? (p1 - cuts[1]) / span : 1;
                    t0 = t0 < 0 ? 0 : t0 > 1 ? 1 : t0, t1 = t1 < 0 ? 0 : t1 > 1 ? 1 : t1;
                    e0[c] = l->c0[c] + (l->c1[c] - l->c0[c]) * t0;
                    e1[c] = l->c0[c] + (l->c1[c] - l->c0[c]) * t1;
                }
                quad_verts(&v[nv], q, l->sdf, none, e0, e1, across, MODE_RRECT);
                nv += 6;
            }
        }
        if (!nv)
            continue;
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(vtx) * (size_t)nv), v, GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, nv);
        G.frame_draws++;
    }
    glBindTexture(GL_TEXTURE_2D, G.bound);
    prof_mark(BS_GFX_LAYER_BACKDROP);
}

/* Draws what bs_gfx_begin's base collected: glClear when that's only the
 * clear colour, else the one pass. */
static void base_emit(void)
{
    B.pending = false;
    if (B.n == 0 && !T.on) {
        if (B.opaque) {
            glClearColor(B.bg[0], B.bg[1], B.bg[2], 1);
            glClear(GL_COLOR_BUFFER_BIT);
            prof_mark(BS_GFX_LAYER_CLEAR);
        }
        return;
    }
    premix();
    /* Distinct (quad, shape) pairs, and the signature. */
    float q[BASE_MAX][4], sh[BASE_MAX][4], c0[BASE_MAX][4], c1[BASE_MAX][4], uv[BASE_MAX][4], lod[BASE_MAX];
    int kinds[BASE_MAX], units[BASE_MAX], rects[BASE_MAX], nr = 0;
    bool lods[BASE_MAX];
    char sig[64] = "";
    for (int i = 0; i < B.n; i++) {
        const base_layer *l = &B.l[i];
        float e[4] = {l->sdf[0] - l->sdf[2], l->sdf[1] - l->sdf[3], l->sdf[0] + l->sdf[2], l->sdf[1] + l->sdf[3]};
        int r = 0;
        while (r < nr && (memcmp(q[r], l->quad, sizeof q[r]) != 0 || memcmp(sh[r], e, sizeof e) != 0))
            r++;
        if (r == nr) {
            memcpy(q[nr], l->quad, sizeof q[nr]);
            memcpy(sh[nr], e, sizeof e);
            nr++;
        }
        kinds[i] = l->kind;
        units[i] = l->unit;
        rects[i] = r;
        memcpy(c0[i], l->c0, sizeof c0[i]);
        memcpy(c1[i], l->c1, sizeof c1[i]);
        float sx = 1.0f / (l->span[2] - l->span[0]), sy = 1.0f / (l->span[3] - l->span[1]);
        uv[i][0] = sx, uv[i][1] = sy, uv[i][2] = -l->span[0] * sx, uv[i][3] = -l->span[1] * sy;
        lod[i] = l->lod;
        lods[i] = l->kind == 2 && l->lod > 0;
        if (l->kind == 2)
            append(sig, sizeof sig, "%c%dr%d", lods[i] ? 'b' : 'i', l->unit, r);
        else
            append(sig, sizeof sig, "%cr%d", l->kind == 0 ? 'h' : 'v', r);
    }
    const base_prog *bp = base_program(sig, kinds, units, rects, lods, B.n, nr);
    if (!bp) {
        base_fallback();
        return;
    }
    glUseProgram(bp->prog);
    glUniform2f(bp->screen, (float)G.fb_w, (float)G.fb_h);
    glUniform1i(bp->opaque, B.opaque);
    glUniform3fv(bp->bg, 1, B.bg);
    if (B.n) {
        glUniform4fv(bp->q, nr, &q[0][0]);
        glUniform4fv(bp->sh, nr, &sh[0][0]);
        glUniform4fv(bp->c0, B.n, &c0[0][0]);
        glUniform4fv(bp->c1, B.n, &c1[0][0]);
        glUniform4fv(bp->uv, B.n, &uv[0][0]);
        glUniform1fv(bp->lod, B.n, lod);
    }
    set_tint_uniforms(bp->tint);
    for (int i = 0; i < B.images; i++) {
        glActiveTexture(GL_TEXTURE1 + (GLenum)i);
        glBindTexture(GL_TEXTURE_2D, B.tex[i]);
    }
    glActiveTexture(GL_TEXTURE0);
    /* Over the clear colour every pixel is written once: no blending, and
     * no clear needed. */
    if (B.opaque)
        glDisable(GL_BLEND);
    bool standin = false;
    for (int i = 0; i < B.n; i++)
        standin = standin || lods[i];
    draw_cells(bp, q, sh, nr, standin ? BS_GFX_LAYER_STANDIN : BS_GFX_LAYER_BACKDROP);
    D.nocc = 0;
    if (B.opaque)
        glEnable(GL_BLEND);
    glUseProgram(G.prog);
}

/* Takes a full-width radius-0 shape into the base pass if nothing has been
 * drawn yet; false = draw it as a quad. */
static bool base_take(const base_layer *l, GLuint texture)
{
    if (!B.pending || G.clip || B.n == BASE_MAX)
        return false;
    if (l->quad[2] - l->quad[0] < BS_CANVAS_W * G.view.scale - 0.5f)
        return false;
    base_layer *d = &B.l[B.n];
    *d = *l;
    if (l->kind == 2) {
        int u = 0;
        while (u < B.images && B.tex[u] != texture)
            u++;
        if (u == BASE_IMAGES)
            return false;
        if (u == B.images)
            B.tex[B.images++] = texture;
        d->unit = u;
        d->tex = texture;
    }
    B.n++;
    return true;
}

static void premul(bs_color c, float out[4])
{
    float a = c.a * G.alpha;
    out[0] = c.r * a, out[1] = c.g * a, out[2] = c.b * a, out[3] = a;
}

void bs_gfx_set_occluder(const bs_rect *r)
{
    O.on = false;
    if (!r || !B.pending || !B.opaque)
        return;
    /* Pixels whose centre is a pixel or more inside: wholly covered. The
     * fill bleeds as bs_gfx_rrect's does. */
    float e[4];
    bleed(*r, 2, e);
    O.x0 = (int)ceilf(e[0] + 1), O.y0 = (int)ceilf(e[1] + 1);
    O.x1 = (int)floorf(e[2] - 1), O.y1 = (int)floorf(e[3] - 1);
    O.x0 = O.x0 < 0 ? 0 : O.x0, O.y0 = O.y0 < 0 ? 0 : O.y0;
    O.x1 = O.x1 > G.fb_w ? G.fb_w : O.x1, O.y1 = O.y1 > G.fb_h ? G.fb_h : O.y1;
    O.on = O.x1 > O.x0 && O.y1 > O.y0;
}

void bs_gfx_set_tint(const bs_gfx_tint *t)
{
    /* What's queued was drawn under the old tint. Nothing drawn yet: the
     * base pass still collects, and takes the tint when it is drawn; but
     * if a tint is on, the base pass is drawn now, under it, so the screen
     * beneath an overlay is dimmed even when its painter drew nothing or
     * only base layers (UR-2). */
    if (B.pending && T.on)
        base_close();
    if (!B.pending)
        batch_end();
    T.on = t != NULL;
    if (t) {
        float s = G.view.scale;
        bleed(t->dim_rect, 2, T.dim_quad); /* a full-screen dim covers the window */
        T.dim_a = t->dim_alpha;
        bs_rect r = t->scrim_rect;
        float w = r.w * s, h = r.h * s, rx = r.x * s + G.view.off_x, ry = r.y * s + G.view.off_y;
        float m = t->scrim_soft * s + 1;
        T.scrim_shape[0] = rx + w / 2, T.scrim_shape[1] = ry + h / 2, T.scrim_shape[2] = w / 2,
        T.scrim_shape[3] = h / 2;
        T.scrim_p[0] = t->scrim_radius * s, T.scrim_p[1] = t->scrim_soft * s, T.scrim_p[2] = t->scrim_alpha;
        T.scrim_quad[0] = rx - m, T.scrim_quad[1] = ry - m, T.scrim_quad[2] = rx + w + m,
        T.scrim_quad[3] = ry + h + m;
    }
    set_tint_uniforms(G.u_tint);
}

void bs_gfx_end(void)
{
    bs_gfx_flush();
    G.draws += G.frame_draws;
    G.last_draws = G.frame_draws;
    G.frames++;
    if (G.frame_draws > G.draws_max)
        G.draws_max = G.frame_draws;
    G.frame_draws = 0;
    glDisable(GL_SCISSOR_TEST);
    G.clip = false;
    if (T.on) {
        T.on = false;
        set_tint_uniforms(G.u_tint);
    }
    /* libmpv renders the next frame's video with this context and asks for
     * GL's defaults (render_gl.h, "OpenGL state"), GL_BLEND by name; begin()
     * sets all of ours again (UR-10). */
    glDisable(GL_BLEND);
    glUseProgram(0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (int i = BASE_IMAGES; i >= 0; i--) { /* unit 0, and 1-4: the base pass's images, the icons' mask */
        glActiveTexture(GL_TEXTURE0 + (GLenum)i);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4); /* text.c and icons.c upload with 1 */
}

bs_view bs_gfx_view(void) { return G.view; }

long bs_gfx_frame_number(void) { return G.frames; }

long bs_gfx_last_frame_draws(void) { return G.last_draws; }

void bs_gfx_set_alpha(float alpha) { G.alpha = alpha; }
float bs_gfx_alpha(void) { return G.alpha; }

void bs_gfx_clip(const bs_rect *r)
{
    batch_end();
    G.clip = r != NULL;
    if (!r) {
        if (!D.deferring)
            glDisable(GL_SCISSOR_TEST);
        return;
    }
    float s = G.view.scale;
    int x0 = (int)floorf(r->x * s + G.view.off_x), x1 = (int)ceilf((r->x + r->w) * s + G.view.off_x);
    int y0 = (int)floorf(r->y * s + G.view.off_y), y1 = (int)ceilf((r->y + r->h) * s + G.view.off_y);
    D.sc[0] = x0, D.sc[1] = G.fb_h - y1, D.sc[2] = x1 - x0, D.sc[3] = y1 - y0;
    if (D.deferring)
        return; /* the batches recorded from now on carry it */
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, G.fb_h - y1, x1 - x0, y1 - y0); /* GL's origin is bottom-left */
}

static void push_quad_dir(float x0, float y0, float x1, float y1, float cx, float cy, float hx, float hy, float u0,
                          float v0, float u1, float v1, bs_color top, bs_color bottom, float rad, int mode, float width,
                          float glow, bool horizontal)
{
    if (B.pending)
        base_close();
    if (G.nv + 6 > MAX_VERTS) {
        batch_end();
        if (D.deferring)
            resolve();
    }
    float at = top.a * G.alpha, ab = bottom.a * G.alpha;
    vtx base = {.hx = hx, .hy = hy, .rad = rad, .mode = (float)mode, .width = width, .glow = glow};
    vtx c[4];
    for (int i = 0; i < 4; i++) {
        c[i] = base;
        bool right = i == 1 || i == 2, low = i >= 2;
        c[i].x = right ? x1 : x0;
        c[i].y = low ? y1 : y0;
        c[i].u = right ? u1 : u0;
        c[i].v = low ? v1 : v0;
        bool second = horizontal ? right : low; /* `bottom` is the right-hand colour when horizontal */
        bs_color col = second ? bottom : top;
        float a = second ? ab : at;
        c[i].r = col.r * a;
        c[i].g = col.g * a;
        c[i].b = col.b * a;
        c[i].a = a;
        c[i].lx = c[i].x - cx;
        c[i].ly = c[i].y - cy;
    }
    vtx *v = &G.verts[G.nv];
    v[0] = c[0], v[1] = c[1], v[2] = c[2], v[3] = c[0], v[4] = c[2], v[5] = c[3];
    G.nv += 6;
}

static void push_quad(float x0, float y0, float x1, float y1, float cx, float cy, float hx, float hy, float u0,
                      float v0, float u1, float v1, bs_color top, bs_color bottom, float rad, int mode, float width,
                      float glow)
{
    push_quad_dir(x0, y0, x1, y1, cx, cy, hx, hy, u0, v0, u1, v1, top, bottom, rad, mode, width, glow, false);
}

/* A canvas rect in window pixels, its sides at the canvas's edge run on
 * `margin` pixels past the window's (full bleed, gfx.h). */
static void bleed(bs_rect r, float margin, float out[4])
{
    bs_rect b = bs_view_bleed(G.view, G.fb_w, G.fb_h, r, margin);
    out[0] = b.x, out[1] = b.y, out[2] = b.x + b.w, out[3] = b.y + b.h;
}

/* A gradient over quad Q (shape: centre cx, cy, half hx, hy) running from
 * c0 to c1 over [g0, g1] along x (horizontal) or y, and holding its end
 * colours outside that span: up to three quads, cut where the span ends,
 * so a full-bleed scrim keeps its look past the canvas. */
static void push_gradient(const float Q[4], float cx, float cy, float hx, float hy, float g0, float g1, bs_color c0,
                          bs_color c1, float rad, bool horizontal)
{
    int a = horizontal ? 0 : 1;
    float cuts[4] = {Q[a], g0, g1, Q[a + 2]};
    for (int i = 0; i < 3; i++) {
        float p0 = cuts[i], p1 = cuts[i + 1];
        if (i != 1 && p1 <= p0)
            continue; /* no run-on on that side */
        bs_color e0 = i == 2 ? c1 : c0, e1 = i == 0 ? c0 : c1;
        float q[4] = {Q[0], Q[1], Q[2], Q[3]};
        q[a] = p0, q[a + 2] = p1;
        push_quad_dir(q[0], q[1], q[2], q[3], cx, cy, hx, hy, 0, 0, 0, 0, e0, e1, rad, MODE_RRECT, 0, 0, horizontal);
    }
}

void bs_gfx_hgradient(bs_rect r, bs_color left, bs_color right)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    float Q[4];
    bleed(r, 0, Q);
    float cx = (Q[0] + Q[2]) / 2, cy = (Q[1] + Q[3]) / 2, hx = (Q[2] - Q[0]) / 2 + 2, hy = (Q[3] - Q[1]) / 2 + 2;
    base_layer l = {.quad = {Q[0], Q[1], Q[2], Q[3]}, .sdf = {cx, cy, hx, hy}, .span = {x0, y0, x0 + w, y0 + h},
                    .kind = 0};
    premul(left, l.c0);
    premul(right, l.c1);
    if (base_take(&l, 0))
        return;
    prof_tag(BS_GFX_LAYER_SCRIM);
    /* Interpolated across: no seams. A large "radius-0" box with no
     * anti-aliasing margin, since it's meant to butt against neighbours. */
    push_gradient(Q, cx, cy, hx, hy, x0, x0 + w, left, right, 0, true);
}

void bs_gfx_rrect(bs_rect r, float radius, bs_color top, bs_color bottom)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    float m = 1; /* so the anti-aliased edge isn't cut off */
    if (radius == 0) {
        /* Full bleed: the shape runs past the window's edge where it
         * reaches the canvas's; the gradient keeps its span. */
        float e[4];
        bleed(r, 2, e);
        float Q[4] = {e[0] - m, e[1] - m, e[2] + m, e[3] + m};
        float cx = (e[0] + e[2]) / 2, cy = (e[1] + e[3]) / 2, hx = (e[2] - e[0]) / 2, hy = (e[3] - e[1]) / 2;
        base_layer l = {.quad = {Q[0], Q[1], Q[2], Q[3]}, .sdf = {cx, cy, hx, hy},
                        .span = {x0 - m, y0 - m, x0 + w + m, y0 + h + m}, .kind = 1};
        premul(top, l.c0);
        premul(bottom, l.c1);
        if (base_take(&l, 0))
            return;
        prof_tag(r.w >= BS_CANVAS_W * 0.9f ? BS_GFX_LAYER_SCRIM : BS_GFX_LAYER_CARDS);
        push_gradient(Q, cx, cy, hx, hy, y0 - m, y0 + h + m, top, bottom, 0, false);
        return;
    }
    prof_tag(BS_GFX_LAYER_CARDS);
    push_quad(x0 - m, y0 - m, x0 + w + m, y0 + h + m, x0 + w / 2, y0 + h / 2, w / 2, h / 2, 0, 0, 0, 0, top, bottom,
              radius * s, MODE_RRECT, 0, 0);
}

void bs_gfx_line(float x0, float y0, float x1, float y1, float width, bs_color c)
{
    float s = G.view.scale;
    float ax = x0 * s + G.view.off_x, ay = y0 * s + G.view.off_y;
    float bx = x1 * s + G.view.off_x, by = y1 * s + G.view.off_y;
    float len = hypotf(bx - ax, by - ay);
    float dx = len > 0 ? (bx - ax) / len : 1, dy = len > 0 ? (by - ay) / len : 0;
    float w = width * s;
    float hx = len / 2 + w / 2, hy = w / 2; /* the capsule's half size */
    float mx = hx + 1, my = hy + 1;         /* so the anti-aliased edge isn't cut off */
    float cx = (ax + bx) / 2, cy = (ay + by) / 2;
    prof_tag(BS_GFX_LAYER_CARDS);
    if (B.pending)
        base_close();
    if (G.nv + 6 > MAX_VERTS) {
        batch_end();
        if (D.deferring)
            resolve();
    }
    float a = c.a * G.alpha;
    vtx c4[4];
    for (int i = 0; i < 4; i++) {
        float sx = (i == 1 || i == 2) ? mx : -mx;
        float sy = i >= 2 ? my : -my;
        c4[i] = (vtx){.hx = hx, .hy = hy, .rad = hy, .mode = MODE_RRECT, .r = c.r * a, .g = c.g * a, .b = c.b * a, .a = a};
        c4[i].x = cx + dx * sx - dy * sy;
        c4[i].y = cy + dy * sx + dx * sy;
        c4[i].lx = sx;
        c4[i].ly = sy;
    }
    vtx *v = &G.verts[G.nv];
    v[0] = c4[0], v[1] = c4[1], v[2] = c4[2], v[3] = c4[0], v[4] = c4[2], v[5] = c4[3];
    G.nv += 6;
}

void bs_gfx_ring(bs_rect r, float radius, float width, float glow, bs_color c)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    float m = BS_RING_REACH(width, glow) * s + 1;
    prof_tag(BS_GFX_LAYER_RING);
    float X0 = x0 - m, Y0 = y0 - m, X1 = x0 + w + m, Y1 = y0 + h + m, cx = x0 + w / 2, cy = y0 + h / 2;
    /* Inside the rect, inset by the corner radius and a pixel, the ring and
     * its glow are zero: leave that hole out and draw the four strips
     * around it (no fragments for most of a card). */
    float in = radius * s + 1;
    float hx0 = x0 + in, hy0 = y0 + in, hx1 = x0 + w - in, hy1 = y0 + h - in;
    if (hx1 - hx0 < 8 || hy1 - hy0 < 8) {
        push_quad(X0, Y0, X1, Y1, cx, cy, w / 2, h / 2, 0, 0, 0, 0, c, c, radius * s, MODE_RING, width * s, glow * s);
        return;
    }
    const float strips[4][4] = {{X0, Y0, X1, hy0}, {X0, hy1, X1, Y1}, {X0, hy0, hx0, hy1}, {hx1, hy0, X1, hy1}};
    for (int i = 0; i < 4; i++)
        push_quad(strips[i][0], strips[i][1], strips[i][2], strips[i][3], cx, cy, w / 2, h / 2, 0, 0, 0, 0, c, c,
                  radius * s, MODE_RING, width * s, glow * s);
}

void bs_gfx_soft_rect(bs_rect r, float radius, float soft, bs_color c)
{
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    float m = soft * s + 1;
    prof_tag(BS_GFX_LAYER_SCRIM);
    push_quad(x0 - m, y0 - m, x0 + w + m, y0 + h + m, x0 + w / 2, y0 + h / 2, w / 2, h / 2, 0, 0, 0, 0, c, c,
              radius * s, MODE_SOFT, soft * s, 0);
}

/* Queued quads all sample one texture; switching flushes them first. */
static void use_texture(GLuint texture)
{
    if (texture != G.bound) {
        batch_end();
        G.bound = texture;
    }
}

void bs_gfx_set_atlas(unsigned texture, int atlas_size)
{
    if (texture != G.atlas && G.bound == G.atlas)
        batch_end();
    G.atlas = texture;
    G.atlas_size = atlas_size;
}

void bs_gfx_glyph(float px, float py, float pw, float ph, float u0, float v0, float u1, float v1, bs_color c)
{
    prof_tag(BS_GFX_LAYER_TEXT);
    use_texture(G.atlas);
    push_quad(px, py, px + pw, py + ph, 0, 0, 0, 0, u0, v0, u1, v1, c, c, 0, MODE_GLYPH, 0, 0);
}

void bs_gfx_mask(unsigned texture, float px, float py, float pw, float ph, float u0, float v0, float u1, float v1,
                 bs_color c)
{
    prof_tag(BS_GFX_LAYER_ICONS);
    if (texture != G.mask) {
        batch_end();
        G.mask = texture;
    }
    push_quad(px, py, px + pw, py + ph, 0, 0, 0, 0, u0, v0, u1, v1, c, c, 0, MODE_MASK, 0, 0);
    G.masked = true;
}

void bs_gfx_image(bs_rect r, float radius, unsigned texture, float opacity)
{
    if (!texture || opacity <= 0)
        return;
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float w = r.w * s, h = r.h * s;
    /* No anti-aliasing margin here: it would stretch the texture's edge. */
    bs_color white = {1, 1, 1, opacity};
    if (radius == 0) {
        base_layer l = {.quad = {x0, y0, x0 + w, y0 + h}, .sdf = {x0 + w / 2, y0 + h / 2, w / 2, h / 2},
                        .span = {x0, y0, x0 + w, y0 + h}, .kind = 2};
        premul(white, l.c0);
        if (base_take(&l, texture))
            return;
    }
    prof_tag(r.w >= BS_CANVAS_W && r.h >= BS_CANVAS_H ? BS_GFX_LAYER_BACKDROP : BS_GFX_LAYER_ART);
    use_texture(texture);
    push_quad(x0, y0, x0 + w, y0 + h, x0 + w / 2, y0 + h / 2, w / 2, h / 2, 0, 0, 1, 1, white, white, radius * s,
              MODE_IMAGE, 0, 0);
}

/* Part [px0, px1) x [py0, py1) of an image quad over x0..x1, y0..y1. */
static void push_image_part(float px0, float py0, float px1, float py1, float x0, float y0, float x1, float y1,
                            float rad, bs_color white)
{
    float w = x1 - x0, h = y1 - y0;
    push_quad(px0, py0, px1, py1, x0 + w / 2, y0 + h / 2, w / 2, h / 2, (px0 - x0) / w, (py0 - y0) / h,
              (px1 - x0) / w, (py1 - y0) / h, white, white, rad, MODE_IMAGE, 0, 0);
}

void bs_gfx_image_opaque(bs_rect r, float radius, unsigned texture, float opacity)
{
    if (!texture || opacity <= 0)
        return;
    if (opaque_art < 0)
        opaque_art = exp_on("BIGSCREEN_EXP_OPAQUE_ART");
    float s = G.view.scale;
    float x0 = r.x * s + G.view.off_x, y0 = r.y * s + G.view.off_y;
    float x1 = x0 + r.w * s, y1 = y0 + r.h * s;
    float rad = radius * s;
    if (opacity * G.alpha < 1 || radius <= 0) {
        bs_gfx_image(r, radius, texture, opacity);
        return;
    }
    if (B.pending)
        base_close();
    /* Inset so the rounded corners' pixels are left out too: a point that
     * far in from both edges is inside the corner's circle. */
    float k = rad * 0.3f;
    add_occluder(x0 + k, y0 + k, x1 - k, y1 - k);
    float in = rad + 1;
    if (!opaque_art || x1 - x0 < 2 * in + 8 || y1 - y0 < 2 * in + 8) {
        bs_gfx_image(r, radius, texture, opacity);
        return;
    }
    bs_color white = {1, 1, 1, opacity};
    prof_tag(BS_GFX_LAYER_ART);
    use_texture(texture);
    if (G.nv + 30 > MAX_VERTS) {
        batch_end();
        if (D.deferring)
            resolve();
    }
    /* The inside, its own batch with blending off; then the rim. */
    batch_end();
    push_image_part(x0 + in, y0 + in, x1 - in, y1 - in, x0, y0, x1, y1, rad, white);
    G.noblend = true;
    batch_end();
    const float strips[4][4] = {{x0, y0, x1, y0 + in}, {x0, y1 - in, x1, y1}, {x0, y0 + in, x0 + in, y1 - in},
                                {x1 - in, y0 + in, x1, y1 - in}};
    for (int i = 0; i < 4; i++)
        push_image_part(strips[i][0], strips[i][1], strips[i][2], strips[i][3], x0, y0, x1, y1, rad, white);
}

void bs_gfx_backdrop(unsigned texture, int tex_w, int tex_h, float opacity, float shade, float lod)
{
    if (!texture || opacity <= 0)
        return;
    bs_rect c = bs_cover_rect((float)tex_w, (float)tex_h, (bs_rect){0, 0, (float)G.fb_w, (float)G.fb_h});
    float x0 = c.x, y0 = c.y, x1 = c.x + c.w, y1 = c.y + c.h;
    bs_color col = {shade, shade, shade, opacity};
    base_layer l = {.quad = {x0, y0, x1, y1}, .sdf = {(x0 + x1) / 2, (y0 + y1) / 2, c.w / 2, c.h / 2},
                    .span = {x0, y0, x1, y1}, .kind = 2, .lod = lod > 0 ? lod : 0, .tw = tex_w, .th = tex_h};
    premul(col, l.c0);
    if (base_take(&l, texture))
        return;
    /* Drawn as a quad (something was drawn before it): not blurred. */
    prof_tag(BS_GFX_LAYER_BACKDROP);
    use_texture(texture);
    push_quad(x0, y0, x1, y1, (x0 + x1) / 2, (y0 + y1) / 2, c.w / 2, c.h / 2, 0, 0, 1, 1, col, col, 0, MODE_IMAGE, 0, 0);
}
