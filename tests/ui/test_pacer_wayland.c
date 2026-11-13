/* The Wayland pacer's waits (src/ui/pacer_linux.c, finding UL-2) on a real
 * libwayland-client connection: wl_display_connect_to_fd on one end of a
 * socketpair, and a fake compositor on a thread at the other that speaks
 * just enough of the wire protocol (sync, the registry with
 * wp_presentation, frame callbacks, presentation feedback). Each case
 * scripts when the compositor answers, goes away, or a signal arrives.
 *
 * A wait that never returns (the spin UL-2 found when the compositor goes
 * away) is caught by an alarm: the test fails after 3 s instead of hanging. */
#include "../test.h"
#include "ui/mono.h"
#include "ui/pacer_wayland.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>

/* ---- The fake compositor ------------------------------------------------ */

typedef struct peer {
    int fd;
    pthread_t main_thread;
    uint32_t surface_id;
    /* The script: ms after the case starts (bs_mono_ms() >= t0 + x); -1 never. */
    int frame_after_ms;    /* answer every frame callback */
    int feedback_after_ms; /* answer every presentation feedback with "presented" */
    int signal_after_ms;   /* SIGUSR1 to the main thread, once */
    int close_after_ms;    /* close the compositor's end */
    _Atomic double t0;     /* 0 = the case hasn't started */
    atomic_bool stop;
    /* The thread's own state. */
    uint32_t registry, presentation;
    uint32_t frames[16], feedbacks[16];
    int nframes, nfeedbacks;
    atomic_bool signalled;
    uint8_t in[8192];
    size_t len;
} peer;

static void send_msg(peer *pe, uint32_t id, uint16_t opcode, const uint32_t *args, int nargs)
{
    uint32_t msg[16];
    msg[0] = id;
    msg[1] = ((uint32_t)(8 + 4 * nargs) << 16) | opcode;
    memcpy(&msg[2], args, sizeof(uint32_t) * (size_t)nargs);
    if (send(pe->fd, msg, (size_t)(8 + 4 * nargs), MSG_NOSIGNAL) < 0)
        perror("peer send");
}

static void send_global(peer *pe, uint32_t registry, uint32_t name, const char *iface, uint32_t version)
{
    uint32_t args[12] = {name};
    uint32_t len = (uint32_t)strlen(iface) + 1;
    args[1] = len;
    memcpy(&args[2], iface, len);
    int words = 2 + (int)((len + 3) / 4);
    args[words] = version;
    send_msg(pe, registry, 0, args, words + 1);
}

static void handle(peer *pe, const uint32_t *m, uint32_t size)
{
    uint32_t id = m[0], op = m[1] & 0xffff;
    if (id == 1 && op == 0) { /* wl_display.sync: answer at once */
        uint32_t serial = 0;
        send_msg(pe, m[2], 0, &serial, 1);
    } else if (id == 1 && op == 1) { /* wl_display.get_registry */
        pe->registry = m[2];
        send_global(pe, pe->registry, 1, "wp_presentation", 1);
    } else if (id == pe->registry && op == 0) { /* wl_registry.bind(name, iface, version, id) */
        pe->presentation = m[size / 4 - 1];
        uint32_t clk = CLOCK_MONOTONIC;
        send_msg(pe, pe->presentation, 0, &clk, 1); /* clock_id */
    } else if (id == pe->surface_id && op == 3) { /* wl_surface.frame */
        if (pe->nframes < 16)
            pe->frames[pe->nframes++] = m[2];
    } else if (pe->presentation && id == pe->presentation && op == 1) { /* wp_presentation.feedback */
        if (pe->nfeedbacks < 16)
            pe->feedbacks[pe->nfeedbacks++] = m[3];
    }
}

static bool due(peer *pe, int after_ms)
{
    double t0 = atomic_load(&pe->t0);
    return after_ms >= 0 && t0 > 0 && bs_mono_ms() >= t0 + after_ms;
}

static void *peer_main(void *arg)
{
    peer *pe = arg;
    while (!atomic_load(&pe->stop) && pe->fd >= 0) {
        struct pollfd pfd = {pe->fd, POLLIN, 0};
        if (poll(&pfd, 1, 2) > 0 && (pfd.revents & POLLIN)) {
            ssize_t n = recv(pe->fd, pe->in + pe->len, sizeof pe->in - pe->len, 0);
            if (n > 0)
                pe->len += (size_t)n;
        }
        size_t at = 0;
        while (pe->len - at >= 8) {
            uint32_t m[2];
            memcpy(m, pe->in + at, 8);
            uint32_t size = m[1] >> 16;
            if (size < 8 || pe->len - at < size)
                break;
            uint32_t msg[64];
            memcpy(msg, pe->in + at, size < sizeof msg ? size : sizeof msg);
            handle(pe, msg, size);
            at += size;
        }
        memmove(pe->in, pe->in + at, pe->len - at);
        pe->len -= at;
        if (!atomic_load(&pe->signalled) && due(pe, pe->signal_after_ms)) {
            atomic_store(&pe->signalled, true);
            pthread_kill(pe->main_thread, SIGUSR1);
        }
        if (due(pe, pe->frame_after_ms)) {
            for (int i = 0; i < pe->nframes; i++) {
                uint32_t time = 1234;
                send_msg(pe, pe->frames[i], 0, &time, 1); /* wl_callback.done */
            }
            pe->nframes = 0;
        }
        if (due(pe, pe->feedback_after_ms)) {
            for (int i = 0; i < pe->nfeedbacks; i++) {
                /* presented: sec hi/lo, nsec, refresh, seq hi/lo, flags */
                uint32_t a[7] = {0, 5, 0, 16666666, 0, 77, 0x1};
                send_msg(pe, pe->feedbacks[i], 1, a, 7);
            }
            pe->nfeedbacks = 0;
        }
        if (due(pe, pe->close_after_ms)) {
            close(pe->fd);
            pe->fd = -1;
        }
    }
    return NULL;
}

/* ---- The rig: a connection, a surface, the pacer, the compositor --------- */

typedef struct rig {
    struct wl_display *display;
    struct wl_surface *surface;
    bs_pacer *pacer;
    peer pe;
    pthread_t thread;
} rig;

static void rig_up(rig *r, int frame_ms, int feedback_ms, int signal_ms, int close_ms)
{
    memset(r, 0, sizeof *r);
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0);
    r->display = wl_display_connect_to_fd(sv[0]);
    CHECK(r->display != NULL);
    /* A surface the compositor never made: the client only needs its id. */
    r->surface = (struct wl_surface *)wl_proxy_create((struct wl_proxy *)r->display, &wl_surface_interface);
    r->pacer = bs_pacer_create_wayland(r->display, r->surface);
    r->pe.fd = sv[1];
    r->pe.main_thread = pthread_self();
    r->pe.surface_id = wl_proxy_get_id((struct wl_proxy *)r->surface);
    r->pe.frame_after_ms = frame_ms;
    r->pe.feedback_after_ms = feedback_ms;
    r->pe.signal_after_ms = signal_ms;
    r->pe.close_after_ms = close_ms;
    pthread_create(&r->thread, NULL, peer_main, &r->pe);
}

/* The case starts: the script's clock runs from now. */
static double rig_go(rig *r)
{
    double now = bs_mono_ms();
    atomic_store(&r->pe.t0, now);
    alarm(3);
    return now;
}

static void rig_down(rig *r)
{
    alarm(0);
    atomic_store(&r->pe.stop, true);
    pthread_join(r->thread, NULL);
    bs_pacer_destroy(r->pacer);
    wl_proxy_destroy((struct wl_proxy *)r->surface);
    wl_display_disconnect(r->display);
    if (r->pe.fd >= 0)
        close(r->pe.fd);
}

static void on_alarm(int sig)
{
    static const char msg[] = "test_pacer_wayland: still inside bs_pacer_wait or bs_pacer_drain after 3 s: "
                              "it spins (UL-2)\n";
    (void)sig;
    ssize_t w = write(2, msg, sizeof msg - 1);
    (void)w;
    _exit(1);
}

static void on_usr1(int sig) { (void)sig; }

/* ---- Cases --------------------------------------------------------------- */

static void test_an_answered_callback_ends_the_wait(void)
{
    rig r;
    rig_up(&r, 30, -1, -1, -1);
    double t = rig_go(&r);
    bs_pacer_before_swap(r.pacer, t);
    CHECK(bs_pacer_pending(r.pacer));
    CHECK(bs_pacer_wait(r.pacer, t + 1000));
    double took = bs_mono_ms() - t;
    CHECK(!bs_pacer_pending(r.pacer));
    CHECK_AT(took >= 25 && took < 900, __FILE__, __LINE__, "answered at 30 ms, the wait took %.0f ms", took);
    rig_down(&r);
}

static void test_no_answer_times_out_at_the_deadline(void)
{
    rig r;
    rig_up(&r, -1, -1, -1, -1);
    double t = rig_go(&r);
    bs_pacer_before_swap(r.pacer, t);
    CHECK(!bs_pacer_wait(r.pacer, t + 60));
    double took = bs_mono_ms() - t;
    CHECK(bs_pacer_pending(r.pacer));
    CHECK_AT(took >= 55 && took < 900, __FILE__, __LINE__, "a 60 ms deadline, the wait took %.0f ms", took);
    /* A deadline already past just polls. */
    double t2 = bs_mono_ms();
    CHECK(!bs_pacer_wait(r.pacer, t2 - 5));
    CHECK(bs_mono_ms() - t2 < 50);
    rig_down(&r);
}

static void test_the_compositor_going_away_ends_the_wait(void)
{
    rig r;
    rig_up(&r, -1, -1, -1, 30);
    double t = rig_go(&r);
    bs_pacer_before_swap(r.pacer, t);
    CHECK(!bs_pacer_wait(r.pacer, t + 1000)); /* the old loop never returned */
    double took = bs_mono_ms() - t;
    CHECK_AT(took < 500, __FILE__, __LINE__, "closed at 30 ms, the wait took %.0f ms of its 1000", took);
    CHECK(wl_display_get_error(r.display) != 0);
    /* The loop's stalled polls after it: each returns at once. */
    for (int i = 0; i < 3; i++) {
        double t2 = bs_mono_ms();
        CHECK(!bs_pacer_wait(r.pacer, t2 + 250));
        CHECK_AT(bs_mono_ms() - t2 < 100, __FILE__, __LINE__, "a wait on a broken connection took %.0f ms",
                 bs_mono_ms() - t2);
    }
    rig_down(&r);
}

static void test_a_signal_during_the_wait_is_not_a_stall(void)
{
    rig r;
    rig_up(&r, 60, -1, 20, -1);
    double t = rig_go(&r);
    bs_pacer_before_swap(r.pacer, t);
    CHECK(bs_pacer_wait(r.pacer, t + 1000)); /* the old loop gave up at the EINTR, 20 ms in */
    double took = bs_mono_ms() - t;
    CHECK(atomic_load(&r.pe.signalled));
    CHECK_AT(took >= 55 && took < 900, __FILE__, __LINE__, "answered at 60 ms, the wait took %.0f ms", took);
    rig_down(&r);
}

static int presented_count;
static bool presented_last;
static void on_presented(void *user, const bs_pacer_presented *pr)
{
    (void)user;
    presented_count++;
    presented_last = pr->presented;
}

static void test_drain_ends_when_the_feedback_is_in(void)
{
    rig r;
    rig_up(&r, -1, 30, -1, -1);
    presented_count = 0;
    CHECK(bs_pacer_set_presentation(r.pacer, on_presented, NULL));
    double t = rig_go(&r);
    bs_pacer_before_swap(r.pacer, t);
    bs_pacer_drain(r.pacer, 1000);
    double took = bs_mono_ms() - t;
    CHECK_INT(presented_count, 1);
    CHECK(presented_last);
    CHECK_AT(took >= 25 && took < 900, __FILE__, __LINE__, "answered at 30 ms, the drain took %.0f ms", took);
    rig_down(&r);
}

static void test_drain_ends_when_the_compositor_goes_away(void)
{
    rig r;
    rig_up(&r, -1, -1, -1, 30);
    presented_count = 0;
    CHECK(bs_pacer_set_presentation(r.pacer, on_presented, NULL));
    double t = rig_go(&r);
    bs_pacer_before_swap(r.pacer, t);
    bs_pacer_drain(r.pacer, 1000); /* the old loop spun until its time limit */
    double took = bs_mono_ms() - t;
    CHECK_INT(presented_count, 0);
    CHECK_AT(took < 500, __FILE__, __LINE__, "closed at 30 ms, the drain took %.0f ms of its 1000", took);
    rig_down(&r);
}

int main(void)
{
    struct sigaction sa = {0};
    sa.sa_handler = on_alarm;
    sigaction(SIGALRM, &sa, NULL);
    sa.sa_handler = on_usr1; /* no SA_RESTART: poll sees EINTR */
    sigaction(SIGUSR1, &sa, NULL);

    RUN(test_an_answered_callback_ends_the_wait);
    RUN(test_no_answer_times_out_at_the_deadline);
    RUN(test_the_compositor_going_away_ends_the_wait);
    RUN(test_a_signal_during_the_wait_is_not_a_stall);
    RUN(test_drain_ends_when_the_feedback_is_in);
    RUN(test_drain_ends_when_the_compositor_goes_away);
    return test_report();
}
