/* Frame pacing on Linux; see pacer.h. From prototype/wayland-frame-pacing (--pace-fc). */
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
    struct wl_callback *callbacks[2]; /* outstanding, oldest first */
    double requested[2];
    int count;
    int max_in_flight; /* 1; 2 with BIGSCREEN_FRAMES_IN_FLIGHT=2 */
    void (*observer)(void *user, uint32_t time_ms);
    void *observer_user;
};

void bs_pacer_set_observer(bs_pacer *p, void (*fn)(void *user, uint32_t time_ms), void *user)
{
    p->observer = fn;
    p->observer_user = user;
}

bs_pacer *bs_pacer_create(SDL_Window *window)
{
    bs_pacer *p = bs_xcalloc(1, sizeof *p);
    const char *fl = getenv("BIGSCREEN_FRAMES_IN_FLIGHT");
    p->max_in_flight = fl && atoi(fl) >= 2 ? 2 : 1;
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
        BS_LOG_I("ui", "Wayland: pacing from our own frame callback (swap interval 0), %d frame%s in flight",
                 p->max_in_flight, p->max_in_flight == 1 ? "" : "s");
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
    for (int i = 0; i < p->count; i++)
        wl_callback_destroy(p->callbacks[i]);
    if (p->surface)
        wl_proxy_wrapper_destroy(p->surface);
    if (p->queue)
        wl_event_queue_destroy(p->queue);
    free(p);
}

bool bs_pacer_owns_frames(const bs_pacer *p) { return p->own; }

const char *bs_pacer_label(const bs_pacer *p, bool json)
{
    if (json)
        return p->own ? "frame_callback" : "swap_interval_1";
    return p->own ? "Wayland frame callback" : "swap interval 1";
}

void bs_pacer_after_swap(bs_pacer *p) {}
/* Pending = at the limit: the next frame has to wait for an answer. */
bool bs_pacer_pending(const bs_pacer *p) { return p->count >= p->max_in_flight; }
double bs_pacer_requested_ms(const bs_pacer *p) { return p->count ? p->requested[0] : 0; }

static void frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
    bs_pacer *p = data;
    wl_callback_destroy(cb);
    for (int i = 0; i < p->count; i++) {
        if (p->callbacks[i] != cb)
            continue;
        for (int j = i + 1; j < p->count; j++) {
            p->callbacks[j - 1] = p->callbacks[j];
            p->requested[j - 1] = p->requested[j];
        }
        p->count--;
        break;
    }
    if (p->observer)
        p->observer(p->observer_user, time);
}

static const struct wl_callback_listener frame_listener = {frame_done};

void bs_pacer_before_swap(bs_pacer *p, double now_ms)
{
    if (!p->own || p->count >= p->max_in_flight)
        return;
    struct wl_callback *cb = wl_surface_frame(p->surface);
    wl_callback_add_listener(cb, &frame_listener, p);
    p->callbacks[p->count] = cb;
    p->requested[p->count] = now_ms;
    p->count++;
}

bool bs_pacer_wait(bs_pacer *p, double deadline_ms)
{
    while (bs_pacer_pending(p)) {
        while (wl_display_prepare_read_queue(p->display, p->queue) != 0)
            wl_display_dispatch_queue_pending(p->display, p->queue);
        if (!bs_pacer_pending(p)) {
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
        if (r <= 0 && bs_pacer_pending(p))
            return false;
    }
    return true;
}
