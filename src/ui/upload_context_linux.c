/* The upload thread's GL context on Linux: a surfaceless EGL context
 * sharing SDL's; see upload_context_os.h. None without EGL (X11 on GLX) or
 * EGL_KHR_surfaceless_context. */
#include "ui/upload_context_os.h"

#include <SDL3/SDL.h>
#include <epoxy/egl.h>
#include <stdlib.h>

#include "core/log.h"
#include "core/util.h"

struct bs_upload_context {
    EGLDisplay dpy;
    EGLContext ctx;
    bool current;
};

bs_upload_context *bs_upload_context_create(void)
{
    EGLDisplay dpy = (EGLDisplay)SDL_EGL_GetCurrentDisplay();
    EGLConfig cfg = (EGLConfig)SDL_EGL_GetCurrentConfig();
    EGLContext share = eglGetCurrentContext();
    if (!dpy || share == EGL_NO_CONTEXT || !epoxy_has_egl_extension(dpy, "EGL_KHR_surfaceless_context"))
        return NULL;
    const EGLint attrs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    eglBindAPI(EGL_OPENGL_API);
    EGLContext ctx = eglCreateContext(dpy, cfg, share, attrs);
    if (ctx == EGL_NO_CONTEXT) {
        BS_LOG_W("ui", "no shared GL context for uploads (EGL error 0x%x): uploading on the loop thread",
                 eglGetError());
        return NULL;
    }
    bs_upload_context *u = bs_xcalloc(1, sizeof *u);
    u->dpy = dpy;
    u->ctx = ctx;
    return u;
}

bool bs_upload_context_make_current(bs_upload_context *u)
{
    eglBindAPI(EGL_OPENGL_API);
    u->current = eglMakeCurrent(u->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, u->ctx);
    if (!u->current)
        BS_LOG_E("ui", "the upload thread's GL context can't be made current (EGL error 0x%x): uploading on the loop thread",
                 eglGetError());
    return u->current;
}

bool bs_upload_context_park(bs_upload_context *u)
{
    (void)u; /* Mesa has no thread per context to stop */
    return false;
}

void bs_upload_context_release(bs_upload_context *u)
{
    if (u->current)
        eglMakeCurrent(u->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    u->current = false;
    eglReleaseThread();
}

void bs_upload_context_destroy(bs_upload_context *u)
{
    if (!u)
        return;
    eglDestroyContext(u->dpy, u->ctx);
    free(u);
}
