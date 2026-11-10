/* The upload thread's GL context on Windows: a second WGL context made by
 * SDL, sharing the loop's (SDL_GL_SHARE_WITH_CURRENT_CONTEXT); see
 * upload_context_os.h. Only with BIGSCREEN_UPLOAD_THREAD=1: on winbox
 * (GTX 9xx) it took art off the loop's frames, but NVIDIA then keeps a
 * second driver thread waking 10 times a second for the process's life,
 * even after the context is destroyed, and won't make one again sharing
 * a context current on another thread (ticket 24). So it is made once and
 * kept, and the default is one context.
 *
 * WGL needs a device context to make a context current, so the upload
 * thread uses the window's: wglMakeCurrent takes any DC of the same pixel
 * format, and that thread never draws to it or swaps. SDL calls
 * wglMakeCurrent itself, not epoxy's wrapper, so epoxy keeps its global
 * function pointers (the same driver behind both contexts) rather than
 * switching to per-thread tables. */
#include "ui/upload_context_os.h"

#include <SDL3/SDL.h>
#include <stdlib.h>

#include "core/log.h"
#include "core/util.h"

struct bs_upload_context {
    SDL_Window *window;
    SDL_GLContext ctx;
    bool current;
};

bool bs_upload_thread_by_default(void) { return false; }

bs_upload_context *bs_upload_context_create(void)
{
    SDL_Window *window = SDL_GL_GetCurrentWindow();
    SDL_GLContext loop = SDL_GL_GetCurrentContext();
    if (!window || !loop)
        return NULL;
    /* Made with the loop's attributes (GL 3.3 core), so the two can share;
     * SDL makes it current here, so the loop's is put back after. */
    int share = 0;
    SDL_GL_GetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, &share);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    SDL_GLContext ctx = SDL_GL_CreateContext(window);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, share);
    if (!ctx) {
        BS_LOG_W("ui", "no shared GL context for uploads (%s): uploading on the loop thread", SDL_GetError());
        SDL_GL_MakeCurrent(window, loop);
        return NULL;
    }
    if (!SDL_GL_MakeCurrent(window, loop)) {
        /* Can't happen in practice; the loop can't go on without its own. */
        BS_LOG_E("ui", "the loop's GL context can't be made current again: %s", SDL_GetError());
        SDL_GL_DestroyContext(ctx);
        return NULL;
    }
    bs_upload_context *u = bs_xcalloc(1, sizeof *u);
    u->window = window;
    u->ctx = ctx;
    return u;
}

bool bs_upload_context_make_current(bs_upload_context *u)
{
    u->current = SDL_GL_MakeCurrent(u->window, u->ctx);
    if (!u->current)
        BS_LOG_E("ui", "the upload thread's GL context can't be made current (%s): uploading on the loop thread",
                 SDL_GetError());
    return u->current;
}

void bs_upload_context_release(bs_upload_context *u)
{
    if (u->current)
        SDL_GL_MakeCurrent(NULL, NULL);
    u->current = false;
}

void bs_upload_context_destroy(bs_upload_context *u)
{
    if (!u)
        return;
    SDL_GL_DestroyContext(u->ctx);
    free(u);
}
