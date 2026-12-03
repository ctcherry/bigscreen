/*
 * The Display backend on Linux (display_os.h): Wayland, over the library in
 * display.h (kde_output_management_v2, or wlr). A Display is an output,
 * named by its connector ("HDMI-A-2").
 *
 * The watcher is a small thread that polls the connection's fd and calls
 * `wake` when something arrives, then waits until the loop has pumped it,
 * so it never spins on unread data. It also calls `wake` once at the
 * deadline bs_display_os_wake_after sets (the adapter's on a request in
 * flight).
 */
#include "display/display_os.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "display/display.h"

typedef void (*wake_fn)(void);

struct bs_display_os {
    bs_display *d;
    bs_display_answers *answers;

    /* The watcher. */
    _Atomic(wake_fn) wake;
    bool watching;
    pthread_t thread;
    int stop_pipe[2];
    pthread_mutex_t lock;
    pthread_cond_t drained;
    uint64_t drain_gen;
    bool stopping;
    int64_t wake_at_ms; /* wake_after's deadline, monotonic ms; 0 = none. Under `lock`. */
};

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bs_display_os *bs_display_os_open(bs_display_answers *answers, char **error)
{
    return bs_display_os_open_within(answers, -1, error);
}

bs_display_os *bs_display_os_open_within(bs_display_answers *answers, int timeout_ms, char **error)
{
    bs_display *d = bs_display_connect_within(NULL, timeout_ms, error);
    if (!d)
        return NULL;
    bs_display_os *os = calloc(1, sizeof *os);
    if (!os)
        abort();
    os->d = d;
    os->answers = answers;
    pthread_mutex_init(&os->lock, NULL);
    pthread_cond_init(&os->drained, NULL);
    return os;
}

static void stop_watching(bs_display_os *os);

void bs_display_os_close(bs_display_os *os)
{
    if (!os)
        return;
    stop_watching(os);
    bs_display_disconnect(os->d);
    pthread_cond_destroy(&os->drained);
    pthread_mutex_destroy(&os->lock);
    free(os);
}

const char *bs_display_os_label(bs_display_os *os) { return bs_display_backend_label(os->d); }

bool bs_display_os_can_switch(bs_display_os *os) { return bs_display_backend_of(os->d) != BS_DISPLAY_BACKEND_NONE; }

void bs_display_os_lost_reason(bs_display_os *os, char *out, size_t size) { bs_display_lost_reason(os->d, out, size); }

bool bs_display_os_current_mode(bs_display_os *os, const char *display, bs_display_os_info *out)
{
    bs_display_output o;
    /* A named output that is disabled is off, as display_os.h says (DC-19):
     * the backstop then says it isn't connected. */
    if (!bs_display_output_find(os->d, display, &o) || !o.enabled || o.current < 0)
        return false;
    *out = (bs_display_os_info){.mode_count = o.mode_count, .hdr_capable = o.hdr_capable};
    snprintf(out->id, sizeof out->id, "%s", o.name); /* the output name is both */
    snprintf(out->name, sizeof out->name, "%s", o.name);
    snprintf(out->description, sizeof out->description, "%s", o.description);
    const bs_display_os_mode *m = &o.modes[o.current];
    out->current = (bs_display_os_mode){
        .width = m->width, .height = m->height, .refresh_mhz = m->refresh_mhz, .hdr = o.hdr, .wcg = o.wcg};
    return true;
}

bool bs_display_os_find_mode(bs_display_os *os, const char *display, const bs_display_os_mode *want,
                             bs_display_os_mode *out)
{
    bs_display_output o;
    if (!bs_display_output_find(os->d, display, &o))
        return false;
    int pick = bs_display_modes_pick(o.modes, o.mode_count, want);
    if (pick < 0)
        return false;
    const bs_display_os_mode *m = &o.modes[pick];
    *out = (bs_display_os_mode){.width = m->width, .height = m->height, .refresh_mhz = m->refresh_mhz};
    return true;
}

static size_t take_results(bs_display_os *os);

uint32_t bs_display_os_set_mode(bs_display_os *os, const char *display, const bs_display_os_mode *mode)
{
    uint32_t id =
        bs_display_request(os->d, display, mode->width, mode->height, mode->refresh_mhz, mode->hdr, mode->wcg);
    /* The request reads what has arrived first (ticket 128), and that may
     * be our output going away, after which it asks nothing. The socket is
     * then empty, so the watcher won't wake for it (Codex R2N-1): queue it
     * now and wake the loop to drain it, on its next pass. */
    if (take_results(os)) {
        wake_fn wake = atomic_load(&os->wake);
        if (wake)
            wake();
    }
    return id;
}

/* KWin keeps no desktop mode of its own to go back to: ask for the one the
 * marker recorded. */
uint32_t bs_display_os_restore_desktop(bs_display_os *os, const char *display, const bs_display_os_mode *old)
{
    return bs_display_os_set_mode(os, display, old);
}

/* Moves what the library has read into the answer queue; how many. */
static size_t take_results(bs_display_os *os)
{
    size_t n = 0;
    bs_display_result r;
    while (bs_display_take_result(os->d, &r)) {
        bs_display_answer a = {.id = r.id, .applied = r.applied};
        snprintf(a.reason, sizeof a.reason, "%s", r.reason);
        bs_display_answers_push(os->answers, &a);
        n++;
    }
    /* Outputs gone and back (ticket 17). */
    bs_display_change c;
    while (bs_display_take_change(os->d, &c)) {
        bs_display_answer a = {.kind = c.back ? BS_DISPLAY_ANSWER_BACK : BS_DISPLAY_ANSWER_GONE};
        snprintf(a.display, sizeof a.display, "%s", c.name);
        bs_display_answers_push(os->answers, &a);
        n++;
    }
    return n;
}

int bs_display_os_pump(bs_display_os *os, uint32_t wait_id, int timeout_ms)
{
    int rc = bs_display_dispatch(os->d);
    pthread_mutex_lock(&os->lock);
    os->drain_gen++;
    pthread_cond_broadcast(&os->drained);
    pthread_mutex_unlock(&os->lock);
    take_results(os);
    if (rc < 0 || !wait_id)
        return rc;
    if (bs_display_answers_has(os->answers, wait_id))
        return 0;
    bs_display_result r = {0};
    int w = bs_display_wait(os->d, wait_id, timeout_ms, &r);
    take_results(os); /* anything that came in while waiting */
    if (w >= 0) {
        bs_display_answer a = {.id = r.id, .applied = r.applied};
        snprintf(a.reason, sizeof a.reason, "%s", r.reason);
        bs_display_answers_push(os->answers, &a);
    }
    return bs_display_lost(os->d) ? -1 : 0; /* a wait that ended with the connection (DC-6) */
}

/* ---- The watcher ------------------------------------------------------------ */

static void *watch(void *arg)
{
    bs_display_os *os = arg;
    for (;;) {
        pthread_mutex_lock(&os->lock);
        int64_t at = os->wake_at_ms;
        pthread_mutex_unlock(&os->lock);
        int timeout = -1;
        if (at) {
            int64_t left = at - mono_ms();
            timeout = left <= 0 ? 0 : left > INT_MAX ? INT_MAX : (int)left;
        }
        struct pollfd fds[2] = {{.fd = bs_display_fd(os->d), .events = POLLIN},
                                {.fd = os->stop_pipe[0], .events = POLLIN}};
        int n = poll(fds, 2, timeout);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            break;
        if (fds[1].revents) {
            /* Told to stop, or wake_after moved the deadline. */
            pthread_mutex_lock(&os->lock);
            bool stop = os->stopping;
            pthread_mutex_unlock(&os->lock);
            if (stop)
                break;
            char byte;
            if (read(os->stop_pipe[0], &byte, 1) < 0) {
                /* nothing to do: the next poll says so again */
            }
            continue;
        }
        if (!fds[0].revents) {
            /* The poll timed out: wake for the deadline once it has passed. */
            pthread_mutex_lock(&os->lock);
            bool due = os->wake_at_ms && mono_ms() >= os->wake_at_ms;
            if (due)
                os->wake_at_ms = 0;
            pthread_mutex_unlock(&os->lock);
            if (!due)
                continue;
        }
        pthread_mutex_lock(&os->lock);
        uint64_t gen = os->drain_gen;
        pthread_mutex_unlock(&os->lock);
        wake_fn wake = atomic_load(&os->wake);
        if (wake)
            wake();
        /* Until the loop has read it, the fd stays readable. */
        pthread_mutex_lock(&os->lock);
        while (os->drain_gen == gen && !os->stopping)
            pthread_cond_wait(&os->drained, &os->lock);
        bool stop = os->stopping;
        pthread_mutex_unlock(&os->lock);
        if (stop || (fds[0].revents & (POLLERR | POLLHUP)))
            break;
    }
    return NULL;
}

void bs_display_os_wake_after(bs_display_os *os, int after_ms)
{
    if (!os->watching)
        return;
    pthread_mutex_lock(&os->lock);
    os->wake_at_ms = after_ms > 0 ? mono_ms() + after_ms : 0;
    pthread_mutex_unlock(&os->lock);
    ssize_t w = write(os->stop_pipe[1], "k", 1); /* the watcher works out its wait again */
    (void)w;
}

static void stop_watching(bs_display_os *os)
{
    if (!os->watching)
        return;
    pthread_mutex_lock(&os->lock);
    os->stopping = true;
    pthread_cond_broadcast(&os->drained);
    pthread_mutex_unlock(&os->lock);
    ssize_t w = write(os->stop_pipe[1], "x", 1);
    (void)w;
    pthread_join(os->thread, NULL);
    close(os->stop_pipe[0]);
    close(os->stop_pipe[1]);
    os->watching = false;
    os->stopping = false;
}

/* The Wayland library reports outputs gone and back itself, through the
 * pump (ticket 17). */
void bs_display_os_displays_changed(bs_display_os *os) { (void)os; }

bool bs_display_os_set_wake(bs_display_os *os, void (*wake)(void))
{
    atomic_store(&os->wake, wake);
    if (!wake) {
        stop_watching(os);
        return true;
    }
    if (os->watching || !bs_display_os_can_switch(os))
        return true;
    if (pipe2(os->stop_pipe, O_CLOEXEC) != 0)
        return false;
    if (pthread_create(&os->thread, NULL, watch, os) != 0) {
        close(os->stop_pipe[0]);
        close(os->stop_pipe[1]);
        return false;
    }
    os->watching = true;
    return true;
}
