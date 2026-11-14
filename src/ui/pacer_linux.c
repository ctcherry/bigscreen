/* Frame pacing on Linux; see pacer.h. From prototype/wayland-frame-pacing (--pace-fc). */
#include "ui/pacer.h"
#include "ui/pacer_wayland.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

#include "presentation-time-client-protocol.h"

#include "core/log.h"
#include "core/util.h"
#include "platform/switches.h"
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
    /* Presentation feedback (pacer.h): bound on our queue when asked for. */
    struct wp_presentation *pres;
    bool pres_tried;
    uint32_t pres_clock;
    struct feedback *feedbacks; /* requested, not yet answered */
    uint64_t pres_frame;        /* the next swap's number */
    void (*pres_fn)(void *user, const bs_pacer_presented *pr);
    void *pres_user;
    long presented, discarded, zero_copy, vsync, flips_logged;
    int last_zero_copy; /* -1 = none yet; for the log's on/off lines */
    bool lost_logged;   /* the broken connection's one log line */
};

typedef struct feedback {
    bs_pacer *p;
    uint64_t frame;
    struct wp_presentation_feedback *obj;
    struct feedback *next;
} feedback;

void bs_pacer_set_observer(bs_pacer *p, void (*fn)(void *user, uint32_t time_ms), void *user)
{
    p->observer = fn;
    p->observer_user = user;
}

/* ---- Presentation feedback --------------------------------------------- */

static void pres_clock_id(void *data, struct wp_presentation *wp, uint32_t clk)
{
    ((bs_pacer *)data)->pres_clock = clk;
}
static const struct wp_presentation_listener pres_listener = {pres_clock_id};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                            uint32_t version)
{
    bs_pacer *p = data;
    if (strcmp(interface, wp_presentation_interface.name) == 0 && !p->pres) {
        uint32_t v = version < (uint32_t)wp_presentation_interface.version ? version
                                                                            : (uint32_t)wp_presentation_interface.version;
        p->pres = wl_registry_bind(registry, name, &wp_presentation_interface, v);
        wp_presentation_add_listener(p->pres, &pres_listener, p);
    }
}
static void registry_remove(void *data, struct wl_registry *registry, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {registry_global, registry_remove};

/* Binds wp_presentation on our queue (once). */
static bool bind_presentation(bs_pacer *p)
{
    if (p->pres_tried)
        return p->pres != NULL;
    p->pres_tried = true;
    if (!p->own)
        return false;
    p->pres_clock = (uint32_t)-1;
    p->last_zero_copy = -1;
    struct wl_display *wrapped = wl_proxy_create_wrapper(p->display);
    wl_proxy_set_queue((struct wl_proxy *)wrapped, p->queue);
    struct wl_registry *registry = wl_display_get_registry(wrapped);
    wl_registry_add_listener(registry, &registry_listener, p);
    wl_display_roundtrip_queue(p->display, p->queue); /* the globals */
    if (p->pres)
        wl_display_roundtrip_queue(p->display, p->queue); /* its clock_id */
    wl_registry_destroy(registry);
    wl_proxy_wrapper_destroy(wrapped);
    if (!p->pres)
        BS_LOG_I("ui", "presentation feedback: the compositor has no wp_presentation");
    else
        BS_LOG_I("ui", "presentation feedback on (wp_presentation v%u, clock %s)", wp_presentation_get_version(p->pres),
                 p->pres_clock == CLOCK_MONOTONIC ? "monotonic" : "not monotonic: no times");
    return p->pres != NULL;
}

static void feedback_done(feedback *f, const bs_pacer_presented *pr)
{
    bs_pacer *p = f->p;
    for (feedback **at = &p->feedbacks; *at; at = &(*at)->next)
        if (*at == f) {
            *at = f->next;
            break;
        }
    wp_presentation_feedback_destroy(f->obj);
    free(f);
    if (pr->presented) {
        p->presented++;
        bool zc = (pr->flags & BS_PRESENT_ZERO_COPY) != 0;
        p->zero_copy += zc;
        p->vsync += (pr->flags & BS_PRESENT_VSYNC) != 0;
        /* The log: the first frame's way, then whenever direct scanout
         * starts or stops (a few dozen lines at most). */
        if ((p->last_zero_copy < 0 || zc != (p->last_zero_copy == 1)) && p->flips_logged < 40) {
            BS_LOG_I("ui", "presentation: frame %llu %s (flags 0x%x)", (unsigned long long)pr->frame,
                     zc ? "scanned out directly (zero copy)"
                        : "not zero copy (composited, or the compositor doesn't say: KWin before 6.8)", pr->flags);
            p->flips_logged++;
        }
        p->last_zero_copy = zc;
    } else {
        p->discarded++;
    }
    if (p->pres_fn)
        p->pres_fn(p->pres_user, pr);
}

static void fb_sync_output(void *data, struct wp_presentation_feedback *fb, struct wl_output *output) {}

static void fb_presented(void *data, struct wp_presentation_feedback *fb, uint32_t sec_hi, uint32_t sec_lo,
                         uint32_t nsec, uint32_t refresh, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags)
{
    feedback *f = data;
    double sec = (double)(((uint64_t)sec_hi << 32) | sec_lo);
    bs_pacer_presented pr = {
        .frame = f->frame,
        .presented = true,
        .time_ms = f->p->pres_clock == CLOCK_MONOTONIC ? sec * 1e3 + (double)nsec / 1e6 : -1,
        .refresh_ms = (double)refresh / 1e6,
        .msc = ((uint64_t)seq_hi << 32) | seq_lo,
        .flags = flags,
    };
    feedback_done(f, &pr);
}

static void fb_discarded(void *data, struct wp_presentation_feedback *fb)
{
    feedback *f = data;
    bs_pacer_presented pr = {.frame = f->frame, .time_ms = -1};
    feedback_done(f, &pr);
}

static const struct wp_presentation_feedback_listener feedback_listener = {fb_sync_output, fb_presented,
                                                                           fb_discarded};

bool bs_pacer_set_presentation(bs_pacer *p, void (*fn)(void *user, const bs_pacer_presented *pr), void *user)
{
    if (!bind_presentation(p))
        return false;
    p->pres_fn = fn;
    p->pres_user = user;
    p->pres_frame = 0;
    return true;
}

/* ---- Waiting on our queue ---------------------------------------------- */

static bool feedback_in(const bs_pacer *p) { return p->feedbacks == NULL; }
static bool callback_answered(const bs_pacer *p) { return !bs_pacer_pending(p); }

/* Reads and dispatches our queue's events until done(p) or the monotonic
 * deadline (one poll when it has passed already). True when done(p).
 * Never spins (finding UL-2): a broken connection (the compositor went
 * away, a protocol error, a failed read or dispatch, POLLERR/POLLHUP with
 * nothing to read) ends it at once, so the loop gets back to SDL, which
 * sees the same break and asks to quit; the deadline is checked after
 * every read; a signal (EINTR) only polls again. */
static bool pump_until(bs_pacer *p, double deadline_ms, bool (*done)(const bs_pacer *))
{
    for (;;) {
        if (wl_display_dispatch_queue_pending(p->display, p->queue) < 0)
            break;
        if (done(p))
            return true;
        if (wl_display_prepare_read_queue(p->display, p->queue) != 0)
            continue; /* events came in meanwhile: dispatch them */
        if (wl_display_flush(p->display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(p->display);
            break;
        }
        double rem = deadline_ms - bs_mono_ms();
        struct pollfd pfd = {wl_display_get_fd(p->display), POLLIN, 0};
        int r = poll(&pfd, 1, rem > 0 ? (int)ceil(rem) : 0);
        if (r < 0 && errno == EINTR) {
            wl_display_cancel_read(p->display);
            continue;
        }
        if (r <= 0) {
            wl_display_cancel_read(p->display);
            wl_display_dispatch_queue_pending(p->display, p->queue);
            return done(p);
        }
        if (!(pfd.revents & POLLIN)) { /* POLLERR, POLLHUP or POLLNVAL alone */
            wl_display_cancel_read(p->display);
            break;
        }
        if (wl_display_read_events(p->display) < 0) /* it released the read */
            break;
        if (bs_mono_ms() >= deadline_ms) {
            wl_display_dispatch_queue_pending(p->display, p->queue);
            return done(p);
        }
    }
    /* The connection is broken; what came in before the break still counts. */
    if (!p->lost_logged) {
        p->lost_logged = true;
        BS_LOG_W("ui", "the Wayland connection is broken (error %d): not waiting for the compositor",
                 wl_display_get_error(p->display));
    }
    return done(p);
}

void bs_pacer_drain(bs_pacer *p, double ms)
{
    if (!p->pres)
        return;
    pump_until(p, bs_mono_ms() + ms, feedback_in);
}

/* ---- Pacing ----------------------------------------------------------- */

static bs_pacer *pacer_new(void)
{
    bs_pacer *p = bs_xcalloc(1, sizeof *p);
    const char *fl = bs_switch_text("BIGSCREEN_FRAMES_IN_FLIGHT");
    p->max_in_flight = fl && atoi(fl) >= 2 ? 2 : 1;
    return p;
}

bs_pacer *bs_pacer_create_wayland(struct wl_display *display, struct wl_surface *surface)
{
    bs_pacer *p = pacer_new();
    p->display = display;
    p->queue = wl_display_create_queue(display);
    p->surface = wl_proxy_create_wrapper(surface);
    wl_proxy_set_queue((struct wl_proxy *)p->surface, p->queue);
    p->own = true;
    return p;
}

bs_pacer *bs_pacer_create(SDL_Window *window)
{
    bs_pacer *p = NULL;
    const char *driver = SDL_GetCurrentVideoDriver();
    if (driver && strcmp(driver, "wayland") == 0) {
        SDL_PropertiesID props = SDL_GetWindowProperties(window);
        struct wl_display *display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
        struct wl_surface *s = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
        if (display && s)
            p = bs_pacer_create_wayland(display, s);
    }
    if (!p)
        p = pacer_new();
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
    if (bs_switch_on("BIGSCREEN_PRESENTATION"))
        bind_presentation(p);
    return p;
}

void bs_pacer_destroy(bs_pacer *p)
{
    if (!p)
        return;
    for (int i = 0; i < p->count; i++)
        wl_callback_destroy(p->callbacks[i]);
    if (p->pres && p->presented + p->discarded > 0)
        BS_LOG_I("ui", "presentation: %ld presented (%.0f%% zero copy, %.0f%% vsync), %ld discarded", p->presented,
                 100.0 * (double)p->zero_copy / (double)(p->presented ? p->presented : 1),
                 100.0 * (double)p->vsync / (double)(p->presented ? p->presented : 1), p->discarded);
    while (p->feedbacks) {
        feedback *f = p->feedbacks;
        p->feedbacks = f->next;
        wp_presentation_feedback_destroy(f->obj);
        free(f);
    }
    if (p->pres)
        wp_presentation_destroy(p->pres);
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
    if (p->pres) {
        /* Feedback for this swap's commit, and whatever came in meanwhile. */
        wl_display_dispatch_queue_pending(p->display, p->queue);
        feedback *f = bs_xcalloc(1, sizeof *f);
        f->p = p;
        f->frame = p->pres_frame++;
        f->obj = wp_presentation_feedback(p->pres, p->surface);
        wp_presentation_feedback_add_listener(f->obj, &feedback_listener, f);
        f->next = p->feedbacks;
        p->feedbacks = f;
    }
    if (!p->own || p->count >= p->max_in_flight)
        return;
    struct wl_callback *cb = wl_surface_frame(p->surface);
    wl_callback_add_listener(cb, &frame_listener, p);
    p->callbacks[p->count] = cb;
    p->requested[p->count] = now_ms;
    p->count++;
}

bool bs_pacer_wait(bs_pacer *p, double deadline_ms) { return pump_until(p, deadline_ms, callback_answered); }

void bs_pacer_forget(bs_pacer *p)
{
    for (int i = 0; i < p->count; i++)
        wl_callback_destroy(p->callbacks[i]);
    p->count = 0;
}
