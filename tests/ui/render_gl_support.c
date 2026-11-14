/* See render_gl_support.h. The reviewer's harness stubs (review UR,
 * work-ur/tex_stubs.c, upctx.c), made one file. */
#include "render_gl_support.h"

#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/art_codec.h"
#include "platform/art_image.h"
#include "platform/art_store.h"
#include "ui/ui.h"
#include "ui/upload_context_os.h"

#ifndef RGL_FONT_DIR
#error "meson passes RGL_FONT_DIR (the source tree's assets/fonts)"
#endif

static EGLDisplay dpy = EGL_NO_DISPLAY;
static EGLConfig cfg;
static EGLSurface surf = EGL_NO_SURFACE;
static EGLContext ctx = EGL_NO_CONTEXT;

bool rgl_upload_contexts;
atomic_int rgl_thread_contexts;
atomic_int rgl_wakes;
atomic_int rgl_hurries[2];
atomic_int rgl_remakes;

const char *rgl_font_dir(void) { return RGL_FONT_DIR; }

void rgl_clean_env(void)
{
    extern char **environ;
    for (;;) {
        char name[256] = "";
        for (char **e = environ; *e; e++)
            if (!strncmp(*e, "BIGSCREEN_", 10)) {
                const char *eq = strchr(*e, '=');
                size_t n = eq ? (size_t)(eq - *e) : strlen(*e);
                if (n < sizeof name) {
                    memcpy(name, *e, n);
                    name[n] = 0;
                }
                break;
            }
        if (!name[0])
            return;
        unsetenv(name);
    }
}

/* A display with no window system: Mesa's surfaceless platform, else the
 * first EGL device. Never EGL_DEFAULT_DISPLAY, which would connect to the
 * desktop's compositor or X server. */
static EGLDisplay offscreen_display(void)
{
    const char *ext = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (!ext)
        return EGL_NO_DISPLAY;
    if (strstr(ext, "EGL_MESA_platform_surfaceless")) {
        EGLDisplay d = eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
        if (d != EGL_NO_DISPLAY && eglInitialize(d, NULL, NULL))
            return d;
    }
    if (strstr(ext, "EGL_EXT_platform_device") && strstr(ext, "EGL_EXT_device_enumeration")) {
        EGLDeviceEXT dev[8];
        EGLint n = 0;
        if (eglQueryDevicesEXT(8, dev, &n))
            for (EGLint i = 0; i < n; i++) {
                EGLDisplay d = eglGetPlatformDisplayEXT(EGL_PLATFORM_DEVICE_EXT, dev[i], NULL);
                if (d != EGL_NO_DISPLAY && eglInitialize(d, NULL, NULL))
                    return d;
            }
    }
    return EGL_NO_DISPLAY;
}

bool rgl_open(const char **why)
{
    dpy = offscreen_display();
    if (dpy == EGL_NO_DISPLAY) {
        *why = "no offscreen EGL display (Mesa surfaceless or an EGL device)";
        return false;
    }
    if (!eglBindAPI(EGL_OPENGL_API)) {
        *why = "EGL has no desktop OpenGL";
        return false;
    }
    const EGLint ca[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_RED_SIZE, 8,
                         EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLint n = 0;
    if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) {
        *why = "no RGBA8 pbuffer config for OpenGL";
        return false;
    }
    const EGLint pa[] = {EGL_WIDTH, RGL_W, EGL_HEIGHT, RGL_H, EGL_NONE};
    surf = eglCreatePbufferSurface(dpy, cfg, pa);
    if (surf == EGL_NO_SURFACE) {
        *why = "no pbuffer";
        return false;
    }
    const EGLint xa[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK,
                         EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xa);
    if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, surf, surf, ctx)) {
        *why = "no OpenGL 3.3 core context";
        return false;
    }
    fprintf(stderr, "GL %s / %s\n", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER));
    return true;
}

void rgl_close(void)
{
    if (dpy == EGL_NO_DISPLAY)
        return;
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (ctx != EGL_NO_CONTEXT)
        eglDestroyContext(dpy, ctx);
    if (surf != EGL_NO_SURFACE)
        eglDestroySurface(dpy, surf);
    eglTerminate(dpy);
    eglReleaseThread();
    dpy = EGL_NO_DISPLAY;
}

/* ---- The loop and the Artwork Pipeline -------------------------------------- */

void bs_ui_wake(unsigned reasons)
{
    (void)reasons;
    atomic_fetch_add(&rgl_wakes, 1);
}
void bs_artwork_hurry(bs_artwork *a, const char *h)
{
    (void)a;
    atomic_fetch_add(&rgl_hurries[!strncmp(h, "bad-", 4)], 1);
}
void bs_artwork_remake(bs_artwork *a, const char *h)
{
    (void)a, (void)h;
    atomic_fetch_add(&rgl_remakes, 1);
}

/* ---- The upload thread's context (upload_context_linux.c's, on our display) - */

struct bs_upload_context {
    EGLContext ctx;
    bool current;
};

bool bs_upload_thread_by_default(void) { return rgl_upload_contexts; }

bool rgl_upload_thread_possible(void) { return epoxy_has_egl_extension(dpy, "EGL_KHR_surfaceless_context"); }

bs_upload_context *bs_upload_context_create(void)
{
    if (!rgl_upload_contexts || !rgl_upload_thread_possible())
        return NULL;
    const EGLint attrs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext c = eglCreateContext(dpy, cfg, eglGetCurrentContext(), attrs);
    if (c == EGL_NO_CONTEXT)
        return NULL;
    bs_upload_context *u = calloc(1, sizeof *u);
    u->ctx = c;
    return u;
}

bool bs_upload_context_make_current(bs_upload_context *u)
{
    eglBindAPI(EGL_OPENGL_API);
    u->current = eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, u->ctx);
    if (u->current)
        atomic_fetch_add(&rgl_thread_contexts, 1);
    return u->current;
}

void bs_upload_context_release(bs_upload_context *u)
{
    if (u->current)
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    u->current = false;
    eglReleaseThread();
}

void bs_upload_context_destroy(bs_upload_context *u)
{
    if (!u)
        return;
    eglDestroyContext(dpy, u->ctx);
    free(u);
}

/* ---- The art store: one in-memory JPEG per variant, for every key ----------- *
 * A key starting "missing-" has no file (ENOENT); one starting "bad-" is a
 * file that will not decode. Every other key gets the variant's JPEG at
 * the size the Artwork Pipeline makes it. */

static pthread_mutex_t hold_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t hold_cond = PTHREAD_COND_INITIALIZER;
static bool holding;
static int held_reads;

void rgl_hold(bool on)
{
    pthread_mutex_lock(&hold_lock);
    holding = on;
    pthread_cond_broadcast(&hold_cond);
    pthread_mutex_unlock(&hold_lock);
}

int rgl_held_reads(void)
{
    pthread_mutex_lock(&hold_lock);
    int n = held_reads;
    pthread_mutex_unlock(&hold_lock);
    return n;
}

static unsigned char *jpg[BS_ART_VARIANT_COUNT];
static size_t jpg_len[BS_ART_VARIANT_COUNT];
struct bs_art_store {
    int open;
};
static struct bs_art_store the_store;

static void make(bs_art_variant v, int w, int h)
{
    if (jpg[v])
        return;
    bs_image img = bs_image_new(w, h, 3);
    for (int i = 0; i < w * h * 3; i++)
        img.px[i] = (unsigned char)(i * 7 + (int)v * 31);
    char *err = NULL;
    if (!bs_image_encode_jpeg(&img, 80, &jpg[v], &jpg_len[v], &err)) {
        fprintf(stderr, "encode: %s\n", err);
        exit(2);
    }
    bs_image_free(&img);
}

bs_art_store *bs_art_store_open(const bs_art_store_options *o)
{
    (void)o;
    make(BS_ART_CARD, BS_ART_POSTER_W, BS_ART_POSTER_H);
    make(BS_ART_LANDSCAPE, BS_ART_LANDSCAPE_W, BS_ART_LANDSCAPE_H);
    make(BS_ART_BACKDROP, BS_ART_BACKDROP_W, BS_ART_BACKDROP_H);
    the_store.open++;
    return &the_store;
}

void bs_art_store_close(bs_art_store *s) { s->open--; }
bs_art_store_reader *bs_art_store_reader_open(bs_art_store *s) { return (bs_art_store_reader *)s; }
void bs_art_store_reader_close(bs_art_store_reader *r) { (void)r; }
void bs_art_key(const char *handle, char key[BS_ART_KEY_MAX]) { snprintf(key, BS_ART_KEY_MAX, "%s", handle); }

int bs_art_store_get(bs_art_store *s, bs_art_store_reader *r, const char *key, bs_art_variant v, unsigned char **data,
                     size_t *len, uint64_t *ns)
{
    (void)s, (void)r, (void)ns;
    if (!strncmp(key, "held-", 5)) {
        pthread_mutex_lock(&hold_lock);
        held_reads++;
        while (holding)
            pthread_cond_wait(&hold_cond, &hold_lock);
        held_reads--;
        pthread_mutex_unlock(&hold_lock);
        key += 5;
    }
    if (!strncmp(key, "missing-", 8) || !jpg[v])
        return ENOENT;
    if (!strncmp(key, "bad-", 4)) {
        static const unsigned char junk[] = "not a picture";
        *data = malloc(sizeof junk);
        memcpy(*data, junk, sizeof junk);
        *len = sizeof junk;
        return 0;
    }
    *data = malloc(jpg_len[v]);
    memcpy(*data, jpg[v], jpg_len[v]);
    *len = jpg_len[v];
    return 0;
}
