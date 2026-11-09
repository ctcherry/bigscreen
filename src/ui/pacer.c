/* Frame pacing; see pacer.h. From prototype/wayland-frame-pacing (--pace-fc). */
#include "ui/pacer.h"

#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

#include "core/log.h"
#include "core/util.h"
#include "ui/mono.h"

struct bs_pacer {
    bool own;
    struct wl_display *display;
    struct wl_event_queue *queue;
    struct wl_surface *surface; /* a wrapper of SDL's surface, on our queue */
    struct wl_callback *callback; /* the pending one, or NULL */
    bool pending;
    double requested_ms;
};

bs_pacer *bs_pacer_create(SDL_Window *window)
{
    bs_pacer *p = bs_xcalloc(1, sizeof *p);
    const char *driver = SDL_GetCurrentVideoDriver();
    if (driver && strcmp(driver, "wayland") == 0) {
        SDL_PropertiesID props = SDL_GetWindowProperties(window);
        p->display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
        struct wl_surface *s = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
        if (p->display && s) {
            p->queue = wl_display_create_queue(p->display);
            p->surface = wl_proxy_create_wrapper(s);
            wl_proxy_set_queue((struct wl_proxy *)p->surface, p->queue);
            p->own = true;
        }
    }
    if (p->own) {
        if (!SDL_GL_SetSwapInterval(0))
            BS_LOG_W("ui", "swap interval 0 refused: %s", SDL_GetError());
        BS_LOG_I("ui", "Wayland: pacing from our own frame callback (swap interval 0)");
    } else {
        if (!SDL_GL_SetSwapInterval(1))
            BS_LOG_W("ui", "swap interval 1 refused: %s", SDL_GetError());
        BS_LOG_I("ui", "%s: swap interval 1", driver ? driver : "unknown video driver");
    }
    return p;
}

void bs_pacer_destroy(bs_pacer *p)
{
    if (!p)
        return;
    if (p->callback)
        wl_callback_destroy(p->callback);
    if (p->surface)
        wl_proxy_wrapper_destroy(p->surface);
    if (p->queue)
        wl_event_queue_destroy(p->queue);
    free(p);
}

bool bs_pacer_owns_frames(const bs_pacer *p) { return p->own; }
bool bs_pacer_pending(const bs_pacer *p) { return p->pending; }
double bs_pacer_requested_ms(const bs_pacer *p) { return p->requested_ms; }

static void frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
    bs_pacer *p = data;
    wl_callback_destroy(cb);
    p->callback = NULL;
    p->pending = false;
}

static const struct wl_callback_listener frame_listener = {frame_done};

void bs_pacer_before_swap(bs_pacer *p, double now_ms)
{
    if (!p->own || p->pending)
        return;
    struct wl_callback *cb = wl_surface_frame(p->surface);
    wl_callback_add_listener(cb, &frame_listener, p);
    p->callback = cb;
    p->pending = true;
    p->requested_ms = now_ms;
}

bool bs_pacer_wait(bs_pacer *p, double deadline_ms)
{
    while (p->pending) {
        while (wl_display_prepare_read_queue(p->display, p->queue) != 0)
            wl_display_dispatch_queue_pending(p->display, p->queue);
        if (!p->pending) {
            wl_display_cancel_read(p->display);
            break;
        }
        wl_display_flush(p->display);
        double rem = deadline_ms - bs_mono_ms();
        struct pollfd pfd = {wl_display_get_fd(p->display), POLLIN, 0};
        int r = poll(&pfd, 1, rem > 0 ? (int)ceil(rem) : 0);
        if (r > 0)
            wl_display_read_events(p->display);
        else
            wl_display_cancel_read(p->display);
        wl_display_dispatch_queue_pending(p->display, p->queue);
        if (r <= 0 && p->pending)
            return false;
    }
    return true;
}
