/* The Display port over src/display/; see display_port.h. */
#include "platform/display_port.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/log.h"
#include "core/util.h"
#include "display/display.h"
#include "display/marker.h"

#define ANSWER_TIMEOUT_MS 3000 /* KWin answers in ~10 ms; this is for a stuck compositor */

typedef void (*wake_fn)(void);

struct bs_display_adapter {
    bs_display_port port;
    bs_display *d; /* NULL: no compositor */
    char *marker_path;
    char *output;  /* NULL: the default */

    /* The request in flight (the core keeps at most one). */
    uint32_t pending_id;
    bool pending_restore;
    bool pending_wrote_marker;

    /* The watcher. */
    _Atomic(wake_fn) wake;
    bool watching;
    pthread_t thread;
    int stop_pipe[2];
    pthread_mutex_t lock;
    pthread_cond_t drained;
    uint64_t drain_gen;
    bool stopping;
};

static int32_t to_mhz(double hz) { return (int32_t)lround(hz * 1000.0); }

static bool find_output(bs_display_adapter *a, bs_display_output *out)
{
    return a->d && bs_display_backend_of(a->d) != BS_DISPLAY_BACKEND_NONE &&
           bs_display_output_find(a->d, a->output, out) && out->current >= 0;
}

/* ---- The port ------------------------------------------------------------ */

static bool port_current_mode(void *self, bs_display_mode *mode)
{
    bs_display_adapter *a = self;
    bs_display_output out;
    if (!find_output(a, &out))
        return false;
    const bs_display_mode_info *m = &out.modes[out.current];
    *mode = (bs_display_mode){.width = m->width, .height = m->height, .refresh_hz = m->refresh_mhz / 1000.0};
    return m->refresh_mhz > 0;
}

static bool ask(bs_display_adapter *a, const bs_display_mode *mode, bool restore)
{
    bs_display_output out;
    if (a->pending_id || !find_output(a, &out))
        return false;
    bool wrote = false;
    int pick = bs_display_pick_mode(out.modes, out.mode_count, mode->width, mode->height, to_mhz(mode->refresh_hz));
    if (pick < 0) {
        BS_LOG_W("display", "%s has no %dx%d mode at %.3f Hz", out.name[0] ? out.name : "the output", mode->width,
                 mode->height, mode->refresh_hz);
        return false;
    }
    if (!restore) {
        if (pick == out.current) {
            /* The nearest mode is the one already set (no exact one): no
             * switch, so no blank screen for nothing. */
            BS_LOG_I("display", "%s has no mode nearer %.3f Hz than its current one", out.name, mode->refresh_hz);
            return false;
        }
        bs_display_marker existing;
        int err = bs_display_marker_read(a->marker_path, &existing);
        if (err) {
            /* None yet (or an unreadable one): record the mode to put back. */
            const bs_display_mode_info *cur = &out.modes[out.current];
            bs_display_marker m = {.width = cur->width, .height = cur->height, .refresh_mhz = cur->refresh_mhz};
            snprintf(m.output, sizeof m.output, "%s", out.name);
            int werr = bs_display_marker_write(a->marker_path, &m);
            if (werr) {
                BS_LOG_E("display", "can't write the display-mode marker %s (%s), so the display isn't switched",
                         a->marker_path, strerror(werr));
                return false;
            }
            wrote = true;
        }
    }
    uint32_t id = bs_display_request_mode(a->d, out.name[0] ? out.name : a->output, mode->width, mode->height,
                                          to_mhz(mode->refresh_hz));
    if (!id) {
        BS_LOG_W("display", "couldn't ask the compositor for %dx%d@%.3f Hz", mode->width, mode->height,
                 mode->refresh_hz);
        if (wrote)
            bs_display_marker_remove(a->marker_path);
        return false;
    }
    a->pending_id = id;
    a->pending_restore = restore;
    a->pending_wrote_marker = wrote;
    BS_LOG_D("display", "asked %s for %dx%d@%.3f Hz (request %u%s)", out.name, mode->width, mode->height,
             mode->refresh_hz, id, wrote ? ", marker written" : "");
    return true;
}

static bool port_request_mode(void *self, const bs_display_mode *mode) { return ask(self, mode, false); }
static bool port_restore_mode(void *self, const bs_display_mode *mode) { return ask(self, mode, true); }

/* The marker after the answer to the request in flight. */
static void settle_marker(bs_display_adapter *a, bool applied)
{
    if (applied && a->pending_restore) {
        int err = bs_display_marker_remove(a->marker_path);
        if (err)
            BS_LOG_W("display", "can't delete the display-mode marker %s: %s", a->marker_path, strerror(err));
    } else if (!applied && !a->pending_restore && a->pending_wrote_marker) {
        bs_display_marker_remove(a->marker_path); /* nothing changed */
    }
    a->pending_id = 0;
}

/* ---- The watcher ------------------------------------------------------------ */

static void *watch(void *arg)
{
    bs_display_adapter *a = arg;
    for (;;) {
        struct pollfd fds[2] = {{.fd = bs_display_fd(a->d), .events = POLLIN}, {.fd = a->stop_pipe[0], .events = POLLIN}};
        int n = poll(fds, 2, -1);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 || fds[1].revents)
            break;
        if (!fds[0].revents)
            continue;
        pthread_mutex_lock(&a->lock);
        uint64_t gen = a->drain_gen;
        pthread_mutex_unlock(&a->lock);
        wake_fn wake = atomic_load(&a->wake);
        if (wake)
            wake();
        /* Until the loop has read it, the fd stays readable. */
        pthread_mutex_lock(&a->lock);
        while (a->drain_gen == gen && !a->stopping)
            pthread_cond_wait(&a->drained, &a->lock);
        bool stop = a->stopping;
        pthread_mutex_unlock(&a->lock);
        if (stop || (fds[0].revents & (POLLERR | POLLHUP)))
            break;
    }
    return NULL;
}

static void stop_watching(bs_display_adapter *a)
{
    if (!a->watching)
        return;
    pthread_mutex_lock(&a->lock);
    a->stopping = true;
    pthread_cond_broadcast(&a->drained);
    pthread_mutex_unlock(&a->lock);
    ssize_t w = write(a->stop_pipe[1], "x", 1);
    (void)w;
    pthread_join(a->thread, NULL);
    close(a->stop_pipe[0]);
    close(a->stop_pipe[1]);
    a->watching = false;
    a->stopping = false;
}

void bs_display_adapter_set_wake(bs_display_adapter *a, void (*wake)(void))
{
    if (!a)
        return;
    atomic_store(&a->wake, wake);
    if (!wake) {
        stop_watching(a);
        return;
    }
    if (a->watching || !a->d || bs_display_backend_of(a->d) == BS_DISPLAY_BACKEND_NONE)
        return;
    if (pipe2(a->stop_pipe, O_CLOEXEC) != 0) {
        BS_LOG_E("display", "can't start the display watcher: %s", strerror(errno));
        return;
    }
    if (pthread_create(&a->thread, NULL, watch, a) != 0) {
        BS_LOG_E("display", "can't start the display watcher thread");
        close(a->stop_pipe[0]);
        close(a->stop_pipe[1]);
        return;
    }
    a->watching = true;
}

size_t bs_display_adapter_drain(bs_display_adapter *a, void (*deliver)(void *ctx, bool applied), void *ctx)
{
    if (!a || !a->d)
        return 0;
    if (bs_display_dispatch(a->d) < 0)
        BS_LOG_W("display", "lost the connection to the compositor's output management");
    pthread_mutex_lock(&a->lock);
    a->drain_gen++;
    pthread_cond_broadcast(&a->drained);
    pthread_mutex_unlock(&a->lock);
    size_t n = 0;
    bs_display_result r;
    while (bs_display_take_result(a->d, &r)) {
        if (!a->pending_id || r.id != a->pending_id)
            continue; /* answered elsewhere (startup's restore waited for its own) */
        BS_LOG_I("display", "%s %s%s%s", a->pending_restore ? "restore" : "switch", r.applied ? "applied" : "failed",
                 r.reason[0] ? ": " : "", r.reason);
        settle_marker(a, r.applied);
        deliver(ctx, r.applied);
        n++;
    }
    return n;
}

/* ---- Lifecycle -------------------------------------------------------------- */

static void log_outputs(bs_display_adapter *a)
{
    BS_LOG_I("display", "output management: %s", bs_display_backend_label(a->d));
    bs_display_output out;
    if (bs_display_output_find(a->d, a->output, &out) && out.current >= 0) {
        const bs_display_mode_info *m = &out.modes[out.current];
        BS_LOG_I("display", "switching %s (%s): now %dx%d@%.3f Hz, %zu modes", out.name, out.description,
                 (int)m->width, (int)m->height, m->refresh_mhz / 1000.0, out.mode_count);
    } else {
        BS_LOG_W("display", "no enabled output%s%s%s: no refresh-rate switching", a->output ? " called \"" : "",
                 a->output ? a->output : "", a->output ? "\"" : "");
    }
}

static void restore_leftover(bs_display_adapter *a, const char *when)
{
    char detail[256];
    if (!a->d || bs_display_backend_of(a->d) == BS_DISPLAY_BACKEND_NONE) {
        bs_display_marker m;
        if (bs_display_marker_read(a->marker_path, &m) == 0)
            BS_LOG_W("display", "%s: a display-mode marker is left in %s, but this session can't switch modes",
                     when, a->marker_path);
        return;
    }
    bs_display_restore r = bs_display_restore_marker(a->d, a->marker_path, ANSWER_TIMEOUT_MS, detail, sizeof detail);
    if (r == BS_DISPLAY_RESTORE_NONE)
        return;
    if (r == BS_DISPLAY_RESTORE_FAILED)
        BS_LOG_W("display", "%s: %s", when, detail);
    else
        BS_LOG_I("display", "%s: %s", when, detail);
}

bs_display_adapter *bs_display_adapter_create(const char *cache_dir, const char *output)
{
    bs_display_adapter *a = bs_xcalloc(1, sizeof *a);
    a->port = (bs_display_port){
        .self = a,
        .current_mode = port_current_mode,
        .request_mode = port_request_mode,
        .restore_mode = port_restore_mode,
    };
    a->marker_path = bs_display_marker_path(cache_dir);
    a->output = output && output[0] ? bs_xstrdup(output) : NULL;
    pthread_mutex_init(&a->lock, NULL);
    pthread_cond_init(&a->drained, NULL);
    char *error = NULL;
    a->d = bs_display_connect(NULL, &error);
    if (!a->d) {
        BS_LOG_I("display", "%s: no refresh-rate switching", error);
        free(error);
    } else {
        log_outputs(a);
    }
    restore_leftover(a, "at startup");
    return a;
}

void bs_display_adapter_settle(bs_display_adapter *a)
{
    if (!a)
        return;
    stop_watching(a);
    if (a->d && a->pending_id) {
        bs_display_result r;
        int rc = bs_display_wait(a->d, a->pending_id, ANSWER_TIMEOUT_MS, &r);
        settle_marker(a, rc == 1);
    }
    if (a->d)
        restore_leftover(a, "at exit");
}

void bs_display_adapter_destroy(bs_display_adapter *a)
{
    if (!a)
        return;
    bs_display_adapter_settle(a);
    bs_display_disconnect(a->d);
    pthread_cond_destroy(&a->drained);
    pthread_mutex_destroy(&a->lock);
    free(a->marker_path);
    free(a->output);
    free(a);
}

const bs_display_port *bs_display_adapter_port(bs_display_adapter *a) { return &a->port; }
