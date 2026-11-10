/* The upload thread's GL context on Windows: a second WGL context sharing
 * the loop's; see upload_context_os.h. winbox (GTX 9xx, DwmFlush
 * pacing) spent up to 5 ms of GPU per frame on art uploaded on the loop
 * thread, over the frame budget's bar.
 *
 * NVIDIA runs a thread per GL context that wakes 10 times a second, idle
 * or not, so the upload thread destroys its context once art has stopped
 * coming (bs_upload_context_park) and makes another for the next upload.
 * It makes it itself with wglCreateContextAttribsARB, sharing the loop's
 * and with the loop's attributes (GL 3.3 core), so the loop never has to
 * stop for it: unlike SDL_GL_CreateContext, that doesn't make the new
 * context current on the calling thread.
 *
 * WGL needs a device context to make a context current, so the upload
 * thread uses the window's: wglMakeCurrent takes any DC of the same pixel
 * format, and that thread never draws to it or swaps. This calls
 * opengl32's wglMakeCurrent, not epoxy's wrapper, as SDL does, so epoxy
 * keeps its global function pointers (the same driver behind both
 * contexts) rather than switching to per-thread tables. */
#include "ui/upload_context_os.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <windows.h>

#include "core/log.h"
#include "core/util.h"

/* WGL_ARB_create_context and WGL_ARB_create_context_profile. */
#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_FLAGS_ARB 0x2094
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126

typedef HGLRC(WINAPI *create_attribs_fn)(HDC dc, HGLRC share, const int *attribs);

struct bs_upload_context {
    HDC dc;      /* the window's */
    HGLRC share; /* the loop's */
    create_attribs_fn create;
    int attribs[9];
    HGLRC ctx; /* NULL while parked */
    bool current;
};

/* A context sharing the loop's, or NULL (logged). Any thread. */
static HGLRC make(bs_upload_context *u)
{
    HGLRC ctx = u->create(u->dc, u->share, u->attribs);
    if (!ctx)
        BS_LOG_W("ui", "no shared GL context for uploads (wglCreateContextAttribsARB, error %lu)",
                 (unsigned long)GetLastError());
    return ctx;
}

bs_upload_context *bs_upload_context_create(void)
{
    HDC dc = wglGetCurrentDC();
    HGLRC share = wglGetCurrentContext();
    if (!dc || !share)
        return NULL;
    /* Only found with a context current, so here, for the upload thread too
     * (the one driver behind every context on this DC). */
    create_attribs_fn create = (create_attribs_fn)(void (*)(void))wglGetProcAddress("wglCreateContextAttribsARB");
    if (!create) {
        BS_LOG_W("ui", "no shared GL context for uploads (no wglCreateContextAttribsARB): uploading on the loop thread");
        return NULL;
    }
    /* The loop's attributes, as SDL made its context from them; SDL's
     * profile and flag bits are WGL's. */
    int major = 3, minor = 3, profile = 0, flags = 0;
    SDL_GL_GetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, &major);
    SDL_GL_GetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, &minor);
    SDL_GL_GetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, &profile);
    SDL_GL_GetAttribute(SDL_GL_CONTEXT_FLAGS, &flags);
    bs_upload_context *u = bs_xcalloc(1, sizeof *u);
    u->dc = dc;
    u->share = share;
    u->create = create;
    int n = 0;
    u->attribs[n++] = WGL_CONTEXT_MAJOR_VERSION_ARB;
    u->attribs[n++] = major;
    u->attribs[n++] = WGL_CONTEXT_MINOR_VERSION_ARB;
    u->attribs[n++] = minor;
    if (profile) {
        u->attribs[n++] = WGL_CONTEXT_PROFILE_MASK_ARB;
        u->attribs[n++] = profile;
    }
    if (flags) {
        u->attribs[n++] = WGL_CONTEXT_FLAGS_ARB;
        u->attribs[n++] = flags;
    }
    u->attribs[n] = 0;
    /* The first one here, so a driver that refuses falls back at once. */
    u->ctx = make(u);
    if (!u->ctx) {
        BS_LOG_W("ui", "uploading art on the loop thread");
        free(u);
        return NULL;
    }
    return u;
}

bool bs_upload_context_make_current(bs_upload_context *u)
{
    if (!u->ctx)
        u->ctx = make(u);
    u->current = u->ctx && wglMakeCurrent(u->dc, u->ctx);
    if (u->ctx && !u->current)
        BS_LOG_E("ui", "the upload thread's GL context can't be made current (error %lu)",
                 (unsigned long)GetLastError());
    return u->current;
}

bool bs_upload_context_park(bs_upload_context *u)
{
    bs_upload_context_release(u);
    if (u->ctx)
        wglDeleteContext(u->ctx);
    u->ctx = NULL;
    return true;
}

void bs_upload_context_release(bs_upload_context *u)
{
    if (u->current)
        wglMakeCurrent(NULL, NULL);
    u->current = false;
}

void bs_upload_context_destroy(bs_upload_context *u)
{
    if (!u)
        return;
    if (u->ctx)
        wglDeleteContext(u->ctx);
    free(u);
}
