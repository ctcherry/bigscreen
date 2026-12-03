/* The Display port over the Display backend; see display_port.h. Shared by
 * every OS: no Wayland or OS calls here, only display/display_os.h. */
#include "platform/display_port.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/tunables.h"
#include "core/util.h"
#include "display/backstop.h"
#include "display/display_os.h"
#include "display/marker.h"
#include "display/timeouts.h"
#include "osfile/mono.h"
#include "osfile/osfile.h"
#include "platform/platform.h"
#include "platform/refresh_count.h"
#include "platform/switches.h"

/* The adapter's own wait for an answer, display/timeouts.h. The core gives
 * a switch at least as long in-session. */
#define ANSWER_TIMEOUT_MS BS_DISPLAY_ADAPTER_ANSWER_MS
_Static_assert(BS_DISPLAY_ANSWER_TIMEOUT_MS >= ANSWER_TIMEOUT_MS,
               "the core's hold for a switch's answer is no shorter than the adapter's own wait");
#define PENDING_TIMEOUT_MS 12000  /* no answer by then: decided from the Display's mode (DC-6) */
#define PENDING_WAKE_SLACK_MS 100 /* the wake is asked for this much later, so it never comes early */
_Static_assert(PENDING_TIMEOUT_MS > BS_DISPLAY_ANSWER_TIMEOUT_MS, "the core's hold ends first");

double (*bs_display_adapter_clock_hook)(void);
const char *(*bs_display_adapter_boot_id_hook)(void);

struct bs_display_adapter {
    bs_display_port port;
    bs_display_os *os; /* NULL: nothing to talk to */
    bs_display_answers answers;
    char *cache_dir;    /* the marker's folder, swept of stale temp files at open */
    char *marker_path;
    char *shown_marker; /* marker_path as the host shows paths, for the log */
    char *output; /* NULL: the default */
    /* The Display once found (ticket 17): it is the one switched, and the
     * one whose going and coming back counts. Kept by its id, which is
     * unique (display_os.h, Codex PX-3); its name is for the log. "" = not
     * found yet. */
    char id[BS_DISPLAY_NAME_MAX];
    char name[BS_DISPLAY_NAME_MAX];

    /* The request in flight (the core keeps at most one). */
    uint32_t pending_id;
    bool pending_restore;
    bool pending_wrote_marker;
    double pending_since_ms;        /* when it was asked (clock_ms) */
    bs_display_os_mode pending_mode; /* the mode asked for */
    unsigned pending_count;          /* its number since boot (0: the count is off), for the answer's line */
    /* A switch left without an answer (timed out, forgotten or lost with
     * the connection) and the Display not at its mode: the compositor may
     * still apply it, so the mode it reports is not the last word until a
     * later request is answered "applied" by the compositor itself (Codex
     * R3L-3). Not by an inference from the mode, nor by a failure (R4B-1).
     * Until then no restore deletes the marker on the mode it reports:
     * not one inferred applied, not the Display-back backstop, not Settle. */
    bool switch_unsure;
    unsigned applied; /* switches and put-backs applied (ticket 34) */
    /* Every mode request sent since boot, kept beside the marker, for the
     * log (ticket 261): "switch applied (switch 53 since boot)". */
    bs_refresh_count switches;
    /* Settled for "closing": the lock may be gone, and a newer instance
     * may own the marker, so the marker is never touched again (ADR 0006,
     * ticket 28). */
    bool settled;

    /* The connection lost (DC-6): the loop's wake, given again to a new
     * backend; whether the one reopen is used; whether our Display was
     * last reported gone (a new connection reports nothing as a change). */
    void (*wake)(void);
    bool reopened;
    bool ours_gone;

    /* Ticket 241: our Display's mode as last seen (width 0: not known),
     * from a read with no request of ours in flight, or from the read
     * after one was decided. A mode that differs at a later read, with
     * nothing of ours in flight, was changed under us (Windows putting the
     * output back to 60 Hz when the TV behind the AVR came back on):
     * `moved` until the drain delivers it. */
    bs_display_os_mode seen;
    bool moved;

    /* The loop's section timing around each backend request (ticket 228). */
    void (*timing_enter)(void *ctx);
    void (*timing_leave)(void *ctx);
    void *timing_ctx;

    /* Opened beside the window (bs_display_adapter_create_beside): the
     * helper thread owns everything above until it is joined, once, by
     * the first call that needs the adapter (gate). */
    pthread_mutex_t gate_lock;
    pthread_t opener;
    atomic_bool opening;  /* the helper is out and not joined yet */
    double open_start_ms; /* when it was started, for the wait line */
    double open_end_ms;   /* when the helper finished */
};

/* Monotonic ms (osfile/mono.h, the loop's clock), for the start-up line. */
static double now_ms(void) { return (double)bs_mono_ns() / 1e6; }

/* The deadline's clock: the real one, or a test's. */
static double clock_ms(void) { return bs_display_adapter_clock_hook ? bs_display_adapter_clock_hook() : now_ms(); }

/* The hand-over (bs_display_adapter_create_beside): joins the helper that
 * opened the adapter, once. Every entry point calls it first, so nothing
 * here runs beside the helper; after the join the helper's writes are
 * visible to whoever joined, and the lock to any later caller. */
static void gate(bs_display_adapter *a)
{
    if (!atomic_load(&a->opening))
        return;
    pthread_mutex_lock(&a->gate_lock);
    if (atomic_load(&a->opening)) {
        double t0 = now_ms();
        pthread_join(a->opener, NULL);
        atomic_store(&a->opening, false);
        BS_LOG_I("display", "the adapter opened beside the window, done %.0f ms after it started; waited %.1f ms "
                            "for it",
                 a->open_end_ms - a->open_start_ms, now_ms() - t0);
    }
    pthread_mutex_unlock(&a->gate_lock);
}

static int32_t to_mhz(double hz) { return (int32_t)lround(hz * 1000.0); }

/* The Display to look up: the one found before (by id), else `output`,
 * else NULL (the default). `output` is resolved once: it may be an alias
 * of the id (Windows: the friendly name, in any case). */
static const char *wanted(const bs_display_adapter *a) { return a->id[0] ? a->id : a->output; }

/* The Display found is ours from now on. */
static void adopt(bs_display_adapter *a, const bs_display_os_info *info)
{
    snprintf(a->id, sizeof a->id, "%s", info->id);
    snprintf(a->name, sizeof a->name, "%s", info->name[0] ? info->name : info->id);
    a->seen = info->current; /* zero when listed by id alone */
    a->moved = false;
}

/* The Display to switch, when it is on and can be switched. */
static bool find_display(bs_display_adapter *a, bs_display_os_info *out)
{
    if (!a->os || !bs_display_os_can_switch(a->os) || !bs_display_os_current_mode(a->os, wanted(a), out) ||
        out->current.width <= 0)
        return false;
    if (!a->id[0])
        adopt(a, out);
    return true;
}

static bool same_mode(const bs_display_os_mode *x, const bs_display_os_mode *y)
{
    return x->width == y->width && x->height == y->height && x->refresh_mhz == y->refresh_mhz;
}

/* ---- The mode changed under us (ticket 241) ------------------------------- */

/* Our Display's mode, read now, or false when it isn't there (or off). */
static bool read_ours(bs_display_adapter *a, bs_display_os_mode *out)
{
    bs_display_os_info info;
    if (!a->os || !a->id[0] || !bs_display_os_current_mode(a->os, a->id, &info) || info.current.width <= 0)
        return false;
    *out = info.current;
    return true;
}

/* A request of ours was decided (or a put-back done): the mode it left is
 * the one seen, and a change seen before it is behind it. */
static void seen_now(bs_display_adapter *a)
{
    bs_display_os_mode m;
    a->seen = read_ours(a, &m) ? m : (bs_display_os_mode){0};
    a->moved = false;
}

/* Reads our Display's mode and compares it with the one last seen. Not
 * while a request of ours is in flight: its answer says what it left
 * (seen_now). A Display that isn't there forgets its mode, and the first
 * read after it is back only remembers it: coming back at another mode is
 * the core's "Display back" check, not this. */
static void look(bs_display_adapter *a)
{
    if (a->pending_id)
        return;
    bs_display_os_mode m;
    if (!read_ours(a, &m)) {
        a->seen = (bs_display_os_mode){0};
        return;
    }
    if (!a->seen.width) {
        a->seen = m;
        return;
    }
    if (same_mode(&m, &a->seen))
        return;
    BS_LOG_I("display", "%s is now %dx%d@%.3f Hz, not %dx%d@%.3f Hz, with no request of ours in flight", a->name,
             (int)m.width, (int)m.height, m.refresh_mhz / 1000.0, (int)a->seen.width, (int)a->seen.height,
             a->seen.refresh_mhz / 1000.0);
    a->seen = m;
    a->moved = true;
}

/* ---- The port ------------------------------------------------------------ */

static bool port_current_mode(void *self, bs_display_mode *mode)
{
    bs_display_adapter *a = self;
    gate(a);
    bs_display_os_info info;
    if (!find_display(a, &info))
        return false;
    *mode = (bs_display_mode){.width = info.current.width,
                              .height = info.current.height,
                              .refresh_hz = info.current.refresh_mhz / 1000.0,
                              .hdr = info.current.hdr == BS_DISPLAY_FLAG_ON    ? BS_DISPLAY_HDR_ON
                                     : info.current.hdr == BS_DISPLAY_FLAG_OFF ? BS_DISPLAY_HDR_OFF
                                                                               : BS_DISPLAY_HDR_KEEP,
                              .hdr_capable = info.hdr_capable};
    return info.current.refresh_mhz > 0;
}

/* The loop's bracket around a request to the backend (ticket 228). Copied
 * at the start: a put-back nested inside the call (WM_ENDSESSION's Settle)
 * leaves the same pair it entered. */
typedef struct timing {
    void (*leave)(void *ctx);
    void *ctx;
} timing;

static timing timing_enter(const bs_display_adapter *a)
{
    timing t = {a->timing_leave, a->timing_ctx};
    if (a->timing_enter && t.leave)
        a->timing_enter(t.ctx);
    else
        t.leave = NULL;
    return t;
}

static void timing_leave(const timing *t)
{
    if (t->leave)
        t->leave(t->ctx);
}

static bool ask(bs_display_adapter *a, const bs_display_mode *mode, bool restore)
{
    bs_display_os_info info;
    if (a->pending_id || !find_display(a, &info))
        return false;
    bool wrote = false;
    const char *display = info.id[0] ? info.id : a->output;
    bs_display_os_mode want = {.width = mode->width, .height = mode->height, .refresh_mhz = to_mhz(mode->refresh_hz)};
    bs_display_os_mode pick;
    if (!bs_display_os_find_mode(a->os, display, &want, &pick)) {
        BS_LOG_W("display", "%s has no %dx%d mode at %.3f Hz", info.name[0] ? info.name : "the output", mode->width,
                 mode->height, mode->refresh_hz);
        return false;
    }
    /* HDR (ticket 03): asked only of a Display that can, and only as a
     * change. */
    uint8_t hdr = !info.hdr_capable                ? BS_DISPLAY_FLAG_KEEP
                  : mode->hdr == BS_DISPLAY_HDR_ON  ? BS_DISPLAY_FLAG_ON
                  : mode->hdr == BS_DISPLAY_HDR_OFF ? BS_DISPLAY_FLAG_OFF
                                                    : BS_DISPLAY_FLAG_KEEP;
    if (hdr && hdr == info.current.hdr)
        hdr = BS_DISPLAY_FLAG_KEEP;
    pick.hdr = hdr;
    if (restore && info.hdr_capable) {
        bs_display_marker recorded;
        if (bs_display_marker_read(a->marker_path, &recorded) == 0 && recorded.wcg &&
            recorded.wcg != info.current.wcg)
            pick.wcg = recorded.wcg; /* as it was before we turned HDR on */
    }
    if (!restore) {
        if (same_mode(&pick, &info.current) && !hdr) {
            /* The nearest mode is the one already set (no exact one): no
             * switch, so no blank screen for nothing. */
            BS_LOG_I("display", "%s has no mode nearer %.3f Hz than its current one", info.name, mode->refresh_hz);
            return false;
        }
        bs_display_marker existing;
        int err = bs_display_marker_read(a->marker_path, &existing);
        bool add_hdr = !err && hdr && !existing.hdr;
        if (err || add_hdr) {
            /* None yet (or an unreadable one): record the Display and the
             * mode to put back. Turning HDR on for the first time records
             * the HDR and WCG to put back too, keeping the mode an earlier
             * switch recorded. */
            bs_display_marker m = {
                .width = info.current.width, .height = info.current.height, .refresh_mhz = info.current.refresh_mhz};
            snprintf(m.display, sizeof m.display, "%s", info.name);
            if (strcmp(info.id, info.name) != 0)
                snprintf(m.device, sizeof m.device, "%s", info.id); /* the id, where the name isn't one */
            if (add_hdr)
                m = existing;
            if (hdr) {
                m.hdr = info.current.hdr;
                m.wcg = info.current.wcg;
            }
            int werr = bs_display_marker_write(a->marker_path, &m);
            if (werr) {
                BS_LOG_E("display", "can't write the display-mode marker %s (%s), so the display isn't switched",
                         a->shown_marker, strerror(werr));
                return false;
            }
            wrote = !add_hdr; /* a marker that was there stays if this fails */
        }
    }
    timing t = timing_enter(a);
    uint32_t id = restore ? bs_display_os_restore_desktop(a->os, display, &pick)
                          : bs_display_os_set_mode(a->os, display, &pick);
    timing_leave(&t);
    if (!id) {
        BS_LOG_W("display", "couldn't ask the compositor for %dx%d@%.3f Hz", mode->width, mode->height,
                 mode->refresh_hz);
        if (wrote)
            bs_display_marker_remove(a->marker_path);
        return false;
    }
    a->pending_id = id;
    a->pending_count = bs_refresh_count_bump(&a->switches);
    a->pending_restore = restore;
    a->pending_wrote_marker = wrote;
    a->pending_since_ms = clock_ms();
    a->pending_mode = pick;
    bs_display_os_wake_after(a->os, PENDING_TIMEOUT_MS + PENDING_WAKE_SLACK_MS);
    BS_LOG_D("display", "asked %s for %dx%d@%.3f Hz%s (request %u%s)", info.name, mode->width, mode->height,
             mode->refresh_hz, pick.hdr == BS_DISPLAY_FLAG_ON ? ", HDR on" : pick.hdr ? ", HDR off" : "", id,
             wrote ? ", marker written" : "");
    return true;
}

static bool port_request_mode(void *self, const bs_display_mode *mode)
{
    gate(self);
    return ask(self, mode, false);
}

static bool port_restore_mode(void *self, const bs_display_mode *mode)
{
    gate(self);
    return ask(self, mode, true);
}

/* The marker after the request in flight is decided: `answered`, by the
 * compositor's own answer; otherwise inferred from the mode it reports. */
static void settle_marker(bs_display_adapter *a, bool applied, bool answered)
{
    if (applied && a->pending_restore) {
        if (a->switch_unsure && !answered) {
            /* The mode it reports is the one asked for, but an earlier
             * switch got no answer and may still apply (R4B-1). */
            BS_LOG_W("display", "an earlier switch got no answer, so the display-mode marker %s stays",
                     a->shown_marker);
        } else {
            int err = bs_display_marker_remove(a->marker_path);
            if (err)
                BS_LOG_W("display", "can't delete the display-mode marker %s: %s", a->shown_marker, strerror(err));
        }
    } else if (!applied && !a->pending_restore && a->pending_wrote_marker) {
        bs_display_marker_remove(a->marker_path); /* nothing changed */
    }
    if (applied && answered)
        a->switch_unsure = false; /* the compositor applied a later request: the earlier one is behind it */
    a->pending_id = 0;
    if (a->os)
        bs_display_os_wake_after(a->os, 0);
}

/* A request that will get no answer. What the Display reports decides it:
 * at the mode asked for, the answer was lost and it applied; otherwise it
 * failed. No answer never deletes a marker a switch wrote (as Settle). */
static void resolve_pending(bs_display_adapter *a, const char *why, void (*deliver)(void *ctx, bool applied), void *ctx)
{
    bs_display_os_info info;
    /* HDR (ticket 03): a request that set it counts only with it so. */
    bool applied = a->os && bs_display_os_current_mode(a->os, wanted(a), &info) &&
                   same_mode(&info.current, &a->pending_mode) &&
                   (!a->pending_mode.hdr || info.current.hdr == a->pending_mode.hdr);
    char count[48];
    bs_refresh_count_suffix(a->pending_count, count, sizeof count);
    BS_LOG_W("display",
             "%s request %u got no answer (%s); the Display is %sat the mode asked for, so it counts as %s%s",
             a->pending_restore ? "restore" : "switch", a->pending_id, why, applied ? "" : "not ",
             applied ? "applied" : "failed", count);
    if (applied) {
        settle_marker(a, true, false); /* a restore deletes the marker (unless switch_unsure); a switch keeps it */
        a->applied++;
    } else {
        if (!a->pending_restore)
            a->switch_unsure = true;
        a->pending_id = 0; /* the marker stays, whoever wrote it */
        if (a->os)
            bs_display_os_wake_after(a->os, 0);
    }
    a->pending_restore = a->pending_wrote_marker = false;
    seen_now(a);
    deliver(ctx, applied);
}

/* ---- The loop's side -------------------------------------------------------- */

void bs_display_adapter_set_wake(bs_display_adapter *a, void (*wake)(void))
{
    if (a)
        gate(a);
    if (a)
        a->wake = wake; /* for a new backend after a lost connection */
    if (!a || !a->os)
        return;
    if (!bs_display_os_set_wake(a->os, wake))
        BS_LOG_E("display", "can't start the display watcher");
}

void bs_display_adapter_set_timing(bs_display_adapter *a, void (*enter)(void *ctx), void (*leave)(void *ctx),
                                   void *ctx)
{
    if (!a)
        return;
    gate(a);
    a->timing_enter = enter;
    a->timing_leave = leave;
    a->timing_ctx = ctx;
}

void bs_display_adapter_displays_changed(bs_display_adapter *a)
{
    if (a)
        gate(a);
    if (!a || !a->os)
        return;
    bs_display_os_displays_changed(a->os);
    /* Windows tells nothing else of a mode set under us (ticket 241): the
     * drain delivers it, so the loop is woken for one. */
    bool was = a->moved;
    look(a);
    if (a->moved && !was && a->wake)
        a->wake();
}

void bs_display_adapter_follow_default(bs_display_adapter *a)
{
    if (a)
        gate(a);
    if (!a || !a->os || a->output || a->pending_id || !bs_display_os_can_switch(a->os))
        return;
    bs_display_os_info info;
    if (a->id[0] && !bs_display_os_current_mode(a->os, a->id, &info))
        return; /* ours is gone: it stays ours until it is back */
    bs_display_marker m;
    if (bs_display_marker_read(a->marker_path, &m) != ENOENT) {
        BS_LOG_D("display", "keeping %s: it is switched", a->name[0] ? a->name : "the Display");
        return; /* switched (or an unreadable marker): restore that one first */
    }
    if (!bs_display_os_current_mode(a->os, NULL, &info) || info.current.width <= 0 || !info.id[0] ||
        strcmp(info.id, a->id) == 0)
        return;
    BS_LOG_I("display", "switching %s (%s) from now on, not %s", info.name, info.description,
             a->name[0] ? a->name : "none");
    adopt(a, &info);
}

/* Whether a gone/back event (by id) is about our Display. Before one was
 * found, a Display coming back becomes ours if it is `output`'s, or with
 * no `output`, any. */
static bool ours(bs_display_adapter *a, const bs_display_answer *r)
{
    if (a->id[0])
        return strcmp(a->id, r->display) == 0;
    if (r->kind != BS_DISPLAY_ANSWER_BACK || !r->display[0])
        return false;
    bs_display_os_info info;
    bool found = bs_display_os_current_mode(a->os, a->output ? a->output : r->display, &info);
    if (a->output && (!found || strcmp(info.id, r->display) != 0))
        return false;
    if (!found || strcmp(info.id, r->display) != 0) {
        info = (bs_display_os_info){0}; /* listed by id alone (an output off) */
        snprintf(info.id, sizeof info.id, "%s", r->display);
    }
    adopt(a, &info);
    return true;
}

/* The backend's connection is gone (DC-6): open a new one, once per run,
 * here on the loop thread (the compositor has just answered on this one,
 * so the new one's roundtrips are quick). A request in flight is decided
 * from the new connection, and our Display's presence is reported where it
 * differs from what was last said. Returns how many were delivered. */
static size_t connection_lost(bs_display_adapter *a, void (*deliver)(void *ctx, bool applied),
                              void (*change)(void *ctx, bool back, const char *display), void *ctx)
{
    char why[160];
    bs_display_os_lost_reason(a->os, why, sizeof why);
    size_t n = 0;
    if (a->reopened) {
        BS_LOG_W("display", "lost the connection to the compositor's output management again (%s): no refresh-rate "
                            "switching until bigscreen starts again",
                 why);
        bs_display_os_close(a->os);
        a->os = NULL;
        if (a->pending_id) {
            resolve_pending(a, "the connection was lost", deliver, ctx);
            n++;
        }
        return n;
    }
    a->reopened = true;
    BS_LOG_W("display", "lost the connection to the compositor's output management (%s); connecting again", why);
    bs_display_os_close(a->os); /* stops the watcher */
    char *error = NULL;
    a->os = bs_display_os_open(&a->answers, &error);
    if (!a->os) {
        BS_LOG_W("display", "%s: no refresh-rate switching until bigscreen starts again", error ? error : "?");
        free(error);
    } else {
        BS_LOG_I("display", "connected again: %s", bs_display_os_label(a->os));
        if (a->wake && !bs_display_os_set_wake(a->os, a->wake))
            BS_LOG_E("display", "can't start the display watcher");
    }
    if (a->pending_id) {
        resolve_pending(a, "the connection was lost", deliver, ctx);
        n++;
    }
    /* A fresh connection reports nothing as a change: say what differs.
     * With no connection nothing is known, and nothing is said. */
    const char *display = wanted(a);
    if (a->os && display) {
        bs_display_os_info info;
        bool present = bs_display_os_current_mode(a->os, display, &info);
        if (a->ours_gone == present) {
            a->ours_gone = !present;
            if (change) {
                change(ctx, present, a->name[0] ? a->name : display);
                n++;
            }
        }
    }
    return n;
}

size_t bs_display_adapter_drain(bs_display_adapter *a, void (*deliver)(void *ctx, bool applied),
                                void (*change)(void *ctx, bool back, const char *display),
                                void (*moved)(void *ctx, const char *display, const bs_display_mode *mode),
                                void *ctx)
{
    if (a)
        gate(a);
    if (!a || !a->os)
        return 0;
    int rc = bs_display_os_pump(a->os, 0, 0);
    size_t n = 0;
    bs_display_answer r;
    /* Answers and the Display's going and coming back, in order. */
    while (bs_display_answers_take(&a->answers, &r)) {
        if (r.kind != BS_DISPLAY_ANSWER_RESULT) {
            bool back = r.kind == BS_DISPLAY_ANSWER_BACK;
            if (!ours(a, &r)) {
                BS_LOG_D("display", "%s %s (not the switched Display)", r.display, back ? "added" : "removed");
                continue;
            }
            a->ours_gone = !back;
            if (change) {
                change(ctx, back, a->name);
                n++;
            }
            continue;
        }
        if (!a->pending_id || r.id != a->pending_id) {
            /* Answered elsewhere (startup's restore waited for its own),
             * or forgotten when the Display went (ticket 17). */
            BS_LOG_D("display", "answer to request %u (%s) ignored: not in flight", r.id,
                     r.applied ? "applied" : "failed");
            continue;
        }
        char count[48];
        bs_refresh_count_suffix(a->pending_count, count, sizeof count);
        BS_LOG_I("display", "%s %s%s%s%s", a->pending_restore ? "restore" : "switch",
                 r.applied ? "applied" : "failed", r.reason[0] ? ": " : "", r.reason, count);
        settle_marker(a, r.applied, true);
        if (r.applied)
            a->applied++;
        seen_now(a);
        deliver(ctx, r.applied);
        n++;
    }
    if (rc < 0)
        n += connection_lost(a, deliver, change, ctx);
    if (a->pending_id && clock_ms() - a->pending_since_ms >= PENDING_TIMEOUT_MS) {
        resolve_pending(a, "in 12 s", deliver, ctx);
        n++;
    }
    /* On Wayland the pump has just read the outputs' modes; on Windows
     * bs_display_adapter_displays_changed read them and woke us. */
    if (a->os)
        look(a);
    if (a->moved) {
        a->moved = false;
        if (moved) {
            bs_display_mode m = {
                .width = a->seen.width, .height = a->seen.height, .refresh_hz = a->seen.refresh_mhz / 1000.0};
            moved(ctx, a->name, &m);
            n++;
        }
    }
    return n;
}

/* ---- Lifecycle -------------------------------------------------------------- */

static void log_displays(bs_display_adapter *a)
{
    BS_LOG_I("display", "output management: %s", bs_display_os_label(a->os));
    bs_display_os_info info;
    if (bs_display_os_current_mode(a->os, a->output, &info) && info.current.width > 0) {
        if (bs_display_os_can_switch(a->os))
            adopt(a, &info); /* ours from now on (ticket 17) */
        char modes[32] = "";
        if (info.mode_count)
            snprintf(modes, sizeof modes, ", %zu modes", info.mode_count);
        BS_LOG_I("display", "switching %s (%s): now %dx%d@%.3f Hz%s", info.name, info.description,
                 (int)info.current.width, (int)info.current.height, info.current.refresh_mhz / 1000.0, modes);
    } else {
        BS_LOG_W("display", "no enabled output%s%s%s: no refresh-rate switching", a->output ? " called \"" : "",
                 a->output ? a->output : "", a->output ? "\"" : "");
    }
}

/* The backstop: a marker left by a run that didn't get to restore (or by
 * a Display that went away while switched, ticket 17). */
static bs_display_restore restore_leftover_as(bs_display_adapter *a, const char *when, bool unsure)
{
    char detail[256];
    bs_display_marker leftover;
    if (bs_display_marker_read(a->marker_path, &leftover) == ENOENT)
        return BS_DISPLAY_RESTORE_NONE; /* the usual start: no Display to ask about */
    if (!a->os || !bs_display_os_can_switch(a->os)) {
        bs_display_marker m;
        if (bs_display_marker_read(a->marker_path, &m) == 0)
            BS_LOG_W("display", "%s: a display-mode marker is left in %s, but this session can't switch modes",
                     when, a->shown_marker);
        return BS_DISPLAY_RESTORE_NONE;
    }
    timing t = timing_enter(a); /* the put-back, and on Wayland the wait for its answer */
    bs_display_restore r =
        unsure ? bs_display_restore_marker_unsure(a->os, &a->answers, a->marker_path, ANSWER_TIMEOUT_MS, detail,
                                                  sizeof detail)
               : bs_display_restore_marker(a->os, &a->answers, a->marker_path, ANSWER_TIMEOUT_MS, detail,
                                           sizeof detail);
    timing_leave(&t);
    if (r == BS_DISPLAY_RESTORE_NONE)
        return r;
    /* A put-back the compositor applied was a request too (ticket 261).
     * One refused or unanswered isn't told apart from none asked, so it
     * isn't counted. */
    char count[48] = "";
    if (r == BS_DISPLAY_RESTORE_DONE)
        bs_refresh_count_suffix(bs_refresh_count_bump(&a->switches), count, sizeof count);
    if (r == BS_DISPLAY_RESTORE_FAILED)
        BS_LOG_W("display", "%s: %s", when, detail);
    else
        BS_LOG_I("display", "%s: %s%s", when, detail, count);
    return r;
}

static bs_display_restore restore_leftover(bs_display_adapter *a, const char *when)
{
    return restore_leftover_as(a, when, false);
}

/* ---- Display loss (ticket 17) ---------------------------------------------------- */

static void port_forget(void *self)
{
    bs_display_adapter *a = self;
    gate(a);
    if (!a->pending_id)
        return;
    /* The marker stays whatever the request was: the backstop settles it
     * when the Display is back. */
    BS_LOG_I("display", "forgetting %s request %u: its answer won't be used", a->pending_restore ? "restore" : "switch",
             a->pending_id);
    if (!a->pending_restore)
        a->switch_unsure = true;
    a->pending_id = 0;
    if (a->os)
        bs_display_os_wake_after(a->os, 0);
    a->pending_restore = a->pending_wrote_marker = false;
}

static bool port_backstop(void *self, bs_display_mode *from, bs_display_mode *to)
{
    bs_display_adapter *a = self;
    gate(a);
    bs_display_os_info info;
    bool known = find_display(a, &info);
    bs_display_marker m;
    bool marked = bs_display_marker_read(a->marker_path, &m) == 0;
    /* An earlier switch with no answer: the mode it reports doesn't delete
     * the marker here either (R4B-1). */
    bs_display_restore r = restore_leftover_as(a, "the Display is back", a->switch_unsure);
    if (r == BS_DISPLAY_RESTORE_DONE)
        a->switch_unsure = false; /* the compositor answered the put-back "applied" */
    if (r != BS_DISPLAY_RESTORE_NONE)
        seen_now(a); /* our put-back, not a change under us */
    if (r != BS_DISPLAY_RESTORE_DONE || !known || !marked)
        return false;
    *from = (bs_display_mode){.width = info.current.width, .height = info.current.height, .refresh_hz = info.current.refresh_mhz / 1000.0};
    *to = (bs_display_mode){.width = m.width, .height = m.height, .refresh_hz = m.refresh_mhz / 1000.0};
    return true;
}

static bs_display_adapter *adapter_new(const char *cache_dir, const char *output)
{
    bs_display_adapter *a = bs_xcalloc(1, sizeof *a);
    a->port = (bs_display_port){
        .self = a,
        .current_mode = port_current_mode,
        .request_mode = port_request_mode,
        .restore_mode = port_restore_mode,
        .forget = port_forget,
        .backstop = port_backstop,
    };
    a->cache_dir = bs_xstrdup(cache_dir);
    a->marker_path = bs_display_marker_path(cache_dir);
    a->shown_marker = bs_path_display(bs_host_fs()->path_style, a->marker_path);
    a->output = output && output[0] ? bs_xstrdup(output) : NULL;
    pthread_mutex_init(&a->gate_lock, NULL);
    atomic_init(&a->opening, false);
    return a;
}

/* Connects, names the Display and runs the next-start backstop. First, as
 * the marker folder's owner, it deletes the temp files a killed marker
 * write left (DC-16). */
static void adapter_open(bs_display_adapter *a)
{
    size_t swept = 0;
    if (bs_osfile_sweep_temps(a->cache_dir, BS_OSFILE_TEMP_STALE_S, &swept) == 0 && swept)
        BS_LOG_I("display", "deleted %zu temp file%s a killed write left in the cache folder", swept,
                 swept == 1 ? "" : "s");
    char boot_id[BS_BOOT_ID_MAX] = "";
    if (bs_display_adapter_boot_id_hook) {
        const char *id = bs_display_adapter_boot_id_hook();
        snprintf(boot_id, sizeof boot_id, "%s", id ? id : "");
    } else {
        bs_boot_id_read(boot_id, sizeof boot_id);
    }
    bs_refresh_count_open(&a->switches, a->cache_dir, boot_id); /* before the backstop's put-back */
    char *error = NULL;
    double t0 = now_ms();
    a->os = bs_display_os_open(&a->answers, &error);
    double t1 = now_ms();
    if (!a->os) {
        BS_LOG_I("display", "%s: no refresh-rate switching", error);
        free(error);
    } else {
        log_displays(a);
    }
    double t2 = now_ms();
    if (restore_leftover(a, "at startup") != BS_DISPLAY_RESTORE_NONE)
        seen_now(a);
    BS_LOG_I("display", "the adapter opened in %.1f ms: backend %.1f, Displays %.1f, the backstop %.1f", now_ms() - t0,
             t1 - t0, t2 - t1, now_ms() - t2);
}

bs_display_adapter *bs_display_adapter_create(const char *cache_dir, const char *output)
{
    bs_display_adapter *a = adapter_new(cache_dir, output);
    adapter_open(a);
    return a;
}

bool bs_display_adapter_open_beside(int marker_err, bool beside)
{
    if (!beside)
        return false; /* BIGSCREEN_EXP_DISPLAY_BESIDE=0: as before */
    return marker_err == ENOENT;
}

static void *opener_main(void *arg)
{
    bs_display_adapter *a = arg;
    adapter_open(a);
    a->open_end_ms = now_ms();
    return NULL;
}

bs_display_adapter *bs_display_adapter_create_beside(const char *cache_dir, const char *output)
{
    bs_display_adapter *a = adapter_new(cache_dir, output);
    bs_display_marker m;
    int err = bs_display_marker_read(a->marker_path, &m);
    if (!bs_display_adapter_open_beside(err, bs_switch_on("BIGSCREEN_EXP_DISPLAY_BESIDE"))) {
        if (err != ENOENT)
            BS_LOG_I("display", "a display-mode marker is left: putting the Display back before the window opens");
        adapter_open(a);
        return a;
    }
    a->open_start_ms = now_ms();
    atomic_store(&a->opening, true);
    if (pthread_create(&a->opener, NULL, opener_main, a) != 0) {
        atomic_store(&a->opening, false);
        BS_LOG_W("display", "couldn't start a thread to open the Display adapter; opening it first");
        adapter_open(a);
    }
    return a;
}

double bs_display_adapter_opened_at_ms(bs_display_adapter *a)
{
    if (!a)
        return -1;
    gate(a);
    return a->open_end_ms > 0 ? a->open_end_ms : -1;
}

void bs_display_adapter_settle(bs_display_adapter *a)
{
    if (a)
        gate(a);
    if (!a || a->settled)
        return;
    a->settled = true;
    if (!a->os)
        return;
    bs_display_os_set_wake(a->os, NULL);
    bool unanswered = false;
    if (a->pending_id) {
        bs_display_answer r;
        int rc = bs_display_wait_answer(a->os, &a->answers, a->pending_id, ANSWER_TIMEOUT_MS, &r);
        /* The answer taken here never reaches the core (the loop has
         * ended), so this is its only line in the log (ticket 240): a quit
         * straight from a film asks the restore as the window closes. */
        const char *what = a->pending_restore ? "restore" : "switch";
        char count[48];
        bs_refresh_count_suffix(a->pending_count, count, sizeof count);
        if (rc == 1)
            BS_LOG_I("display", "at exit: %s applied%s", what, count);
        else if (rc == 0)
            BS_LOG_W("display", "at exit: %s failed%s%s%s", what, r.reason[0] ? ": " : "", r.reason, count);
        else
            BS_LOG_W("display", "at exit: the %s in flight got no answer within %d ms%s", what, ANSWER_TIMEOUT_MS,
                     count);
        /* No answer is not a failure: the marker stays for the restore
         * below. Nor is the mode the Display reports then the last word
         * (PX-5): a switch the compositor holds may apply after it. */
        unanswered = rc < 0 && !a->pending_restore;
        if (rc < 0)
            a->pending_id = 0;
        else
            settle_marker(a, rc == 1, true);
    }
    /* An earlier switch that left unanswered counts the same (R3L-3). */
    restore_leftover_as(a, "at exit", unanswered || a->switch_unsure);
}

void bs_display_adapter_destroy(bs_display_adapter *a)
{
    if (!a)
        return;
    bs_display_adapter_settle(a); /* joins the helper; does nothing after the quit path's settle */
    bs_display_os_close(a->os);
    pthread_mutex_destroy(&a->gate_lock);
    bs_refresh_count_close(&a->switches);
    free(a->cache_dir);
    free(a->marker_path);
    free(a->shown_marker);
    free(a->output);
    free(a);
}

const bs_display_port *bs_display_adapter_port(bs_display_adapter *a) { return &a->port; }

/* No gate: only the drain, after the hand-over, counts these. */
unsigned bs_display_adapter_applied(const bs_display_adapter *a) { return a ? a->applied : 0; }
