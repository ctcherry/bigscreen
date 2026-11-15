/*
 * Display loss (Windows ticket 17; spec module 14, wayfinder 18): what
 * happens when the Display (the TV) goes away and comes back. Shared by
 * every OS: the Display port reports gone and back by name, and the policy
 * is here, beside the switch (playback_switch.c). See playback.h for the
 * rules.
 *
 * The state lives in p->display, which outlives sessions: a TV can go away
 * between films too (then only the window hides). Timing is the Clock's.
 */
#include <math.h>
#include <stdio.h>

#include "core/core_internal.h"
#include "core/display_rules.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/playback_internal.h"
#include "core/tunables.h"

static const bs_display_port *display_port(const bs_core *core) { return bs_core_ports(core)->display; }

/* A switch or restore in flight, or the TV/AVR still re-locking after our
 * last change: hotplug blips are expected, so removals don't count. */
static bool settling(const bs_playback *p, int64_t now)
{
    return p->display.pending != BS_PB_DISPLAY_IDLE || now < p->display.settled_ms;
}

static bool same_mode(const bs_display_mode *a, const bs_display_mode *b)
{
    return a->width == b->width && a->height == b->height &&
           fabs(a->refresh_hz - b->refresh_hz) <= b->refresh_hz * BS_DISPLAY_RATE_LOOSE;
}

/* Loaded and playing, paused or held. (Still starting, the first frame
 * stays paused instead: bs_pb_loss_on_loaded.) */
static bool in_session(const bs_playback *p)
{
    return p->active &&
           (p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED || p->phase == BS_PLAYBACK_HOLD);
}

/* Paused at the first frame without having played: the overlay starts and
 * comes up, as on any pause. Also for not presenting. */
void bs_pb_pause_unstarted(bs_core *core, bs_playback *p, const char *why)
{
    p->hold_waiting = false;
    p->hold_due_ms = -1;
    p->start_waits_presenting = false;
    p->begun = true;
    p->phase = BS_PLAYBACK_PLAYING;
    bs_pb_overlay_begin(core, p);
    bs_pb_set_paused(core, p, true, why);
}

/* ---- Coming back inside the grace ------------------------------------------- */

/* The Display came back before it counted as gone, or its mode changed
 * under us (`under_us`, ticket 241). If it lost the mode we switched it to,
 * ask for it again and hold for Settle.
 *
 * Ticket 260: a playing film is paused before the switch is asked, since on
 * Windows the switch runs inside the request (a second or more) and the
 * sound must stop first; after the hold it stays paused until Play
 * (bs_pb_loss_hold_over). A first start's hold isn't paused (nothing plays
 * yet) and starts as usual.
 *
 * Returns whether the Screen Model changed (the hold, or a pause whose ask
 * then failed); `*asked` says whether the switch was asked for again,
 * answered or not, which is what counts toward
 * BS_DISPLAY_MODE_RESWITCH_MAX (mode_check): a failed ask counts too, as it
 * paused the film all the same. */
static bool check_mode(bs_core *core, bs_playback *p, bool under_us, bool *asked)
{
    struct bs_pb_display *d = &p->display;
    *asked = false;
    if (!d->switched || d->pending != BS_PB_DISPLAY_IDLE || !p->active)
        return false;
    /* Read before anything changes: bs_pb_set_paused changes the phase. */
    bool was_playing = p->phase == BS_PLAYBACK_PLAYING;
    bool was_paused = p->phase == BS_PLAYBACK_PAUSED;
    bool was_hold = p->phase == BS_PLAYBACK_HOLD;
    if (!was_playing && !was_paused && !was_hold)
        return false;
    bs_display_mode cur;
    if (!bs_pb_switch_current_mode(core, &cur) || same_mode(&cur, &d->to))
        return false;
    const bs_display_port *port = display_port(core);
    const char *how = under_us ? "is at" : "came back at";
    const char *why = under_us ? " (the mode changed under us)" : "";
    if (!port->request_mode) {
        /* Nothing would block: nothing is paused. */
        BS_LOG_W("display", "%s %s %.3f Hz, not %.3f Hz%s, and the switch couldn't be asked for again", d->name, how,
                 cur.refresh_hz, d->to.refresh_hz, why);
        return false;
    }
    /* Logged before asking, as the first switch is (playback_switch.c). */
    BS_LOG_I("display", "%s %s %.3f Hz, not %.3f Hz%s: switching again", d->name, how, cur.refresh_hz,
             d->to.refresh_hz, why);
    if (was_playing) {
        const bs_player_port *player = bs_core_ports(core)->player;
        player->set_pause(player->self, true);
        bs_pb_set_paused(core, p, true,
                         under_us ? "the Display's mode changed under us: held for the switch again and its Settle"
                                  : "the Display came back at another rate: held for the switch again and its Settle");
    }
    *asked = true;
    d->asked_ms = bs_pb_monotonic_now(core);
    if (!port->request_mode(port->self, &d->to)) {
        if (was_hold) {
            BS_LOG_W("display", "%s: the switch to %.3f Hz couldn't be asked for again", d->name, d->to.refresh_hz);
            return false; /* the start's hold goes on as it was */
        }
        BS_LOG_W("display", "%s: the switch to %.3f Hz couldn't be asked for again: stays paused until Play", d->name,
                 d->to.refresh_hz);
        return was_playing;
    }
    d->switched_before = true;
    d->pending = BS_PB_DISPLAY_SWITCHING;
    d->from = cur;
    if (!was_hold)
        p->reswitch_hold = true; /* paused for the answer and Settle, and after them */
    bs_pb_switch_hold_waiting(core, p);
    return true;
}

/* The re-switch hold is over (its Settle, no answer in time, or a failed
 * answer): the film stays paused until Play, at the rate the Display has
 * now, with the Playback Overlay up and undimmed as after a Display loss
 * (ticket 260). Play then resumes it with nothing more asked. */
bool bs_pb_loss_hold_over(bs_core *core, bs_playback *p)
{
    if (!p->reswitch_hold)
        return false;
    p->reswitch_hold = false;
    p->hold_waiting = false;
    p->hold_due_ms = -1;
    p->phase = BS_PLAYBACK_PAUSED; /* paused on the way into the hold, and logged then */
    bs_display_mode mode;
    const bs_player_port *player = bs_core_ports(core)->player;
    if (bs_pb_switch_current_mode(core, &mode) && player->set_display_fps_override)
        player->set_display_fps_override(player->self, mode.refresh_hz);
    BS_LOG_I("display", "the re-switch hold is over: stays paused until Play");
    bs_pb_overlay_paused_changed(core, p); /* the overlay, up and undimmed */
    return true;
}

/* ---- Lost, and back ------------------------------------------------------------ */

static void lose(bs_core *core, bs_playback *p, int64_t now)
{
    struct bs_pb_display *d = &p->display;
    d->lost = true;
    d->grace = false;
    BS_LOG_I("display", "%s gone for %lld ms: the switch ends and the window counts as hidden", d->name,
             (long long)(now - d->absent_since_ms));
    /* Cancel what was asked: its answer, if it ever comes, is ignored. */
    if (d->pending != BS_PB_DISPLAY_IDLE) {
        BS_LOG_I("display", "the %s in flight is cancelled",
                 d->pending == BS_PB_DISPLAY_SWITCHING ? "switch" : "restore");
        const bs_display_port *port = display_port(core);
        if (port && port->forget)
            port->forget(port->self);
    }
    d->pending = BS_PB_DISPLAY_IDLE;
    d->restore_when_answered = false;
    /* No restore against a missing Display: the marker stays, and the
     * backstop settles it when the Display is back. */
    if (d->switched)
        BS_LOG_I("display", "forgetting the switch to %.3f Hz; the marker stays", d->to.refresh_hz);
    d->switched = false;
    d->settled_ms = 0;
    p->mode_check_due = false; /* nothing of ours is switched now */
    if (!in_session(p))
        return; /* away from playback: only the window hides */
    p->loss_paused = true;
    char why[sizeof d->name + 64];
    snprintf(why, sizeof why, "the Display is gone (%s)", d->name);
    if (p->phase == BS_PLAYBACK_PLAYING) {
        const bs_player_port *player = bs_core_ports(core)->player;
        player->set_pause(player->self, true);
        bs_pb_set_paused(core, p, true, why); /* saves the Resume Point */
    } else if (p->phase == BS_PLAYBACK_HOLD) {
        if (p->reswitch_hold) {
            /* Paused on the way into the hold, and logged then. */
            p->reswitch_hold = false;
            p->hold_waiting = false;
            p->hold_due_ms = -1;
            p->phase = BS_PLAYBACK_PAUSED; /* paused on the way into the hold */
        } else {
            snprintf(why, sizeof why, "the Display is gone (%s), at the first frame", d->name);
            bs_pb_pause_unstarted(core, p, why);
        }
    }
}

/* The startup backstop against the marker: put back the mode it names, or
 * delete it if the Display already has it. */
static void backstop(bs_core *core, bs_playback *p, int64_t now)
{
    const bs_display_port *port = display_port(core);
    bs_display_mode from, to;
    if (port && port->backstop && port->backstop(port->self, &from, &to))
        p->display.settled_ms = now + bs_display_relock_delay_ms(from.refresh_hz, to.refresh_hz,
                                                                 &bs_core_config(core)->playback);
}

bool bs_playback_on_display_gone(bs_core *core, bs_playback *p, const char *name)
{
    struct bs_pb_display *d = &p->display;
    int64_t now = bs_pb_monotonic_now(core);
    BS_LOG_I("display", "Display gone: %s at %lld ms", name, (long long)now);
    if (d->absent)
        return false;
    snprintf(d->name, sizeof d->name, "%s", name);
    d->absent = true;
    d->absent_since_ms = now;
    if (settling(p, now)) {
        BS_LOG_I("display", "ignored for now: a switch, a restore or its Settle hold is under way");
        d->grace = false;
        return false;
    }
    d->grace = true;
    d->grace_due_ms = now + BS_DISPLAY_LOSS_GRACE_MS;
    return false;
}

bool bs_playback_on_display_back(bs_core *core, bs_playback *p, const char *name)
{
    struct bs_pb_display *d = &p->display;
    int64_t now = bs_pb_monotonic_now(core);
    if (!d->absent) {
        BS_LOG_I("display", "Display back: %s at %lld ms", name, (long long)now);
        return false;
    }
    BS_LOG_I("display", "Display back: %s at %lld ms, after %lld ms", name, (long long)now,
             (long long)(now - d->absent_since_ms));
    snprintf(d->name, sizeof d->name, "%s", name);
    d->absent = false;
    d->grace = false;
    bool was_lost = d->lost;
    d->lost = false;
    /* Nothing of ours is switched or asked (lost, or a restore that
     * couldn't be asked while it was away): a marker left is settled now. */
    bool changed = false;
    if (!d->switched && d->pending == BS_PB_DISPLAY_IDLE) {
        backstop(core, p, now);
    } else {
        bool asked;
        changed = check_mode(core, p, false, &asked);
    }
    if (!was_lost)
        return changed;
    if (p->active && p->phase == BS_PLAYBACK_PAUSED)
        bs_pb_overlay_paused_changed(core, p); /* the overlay, up and undimmed */
    return true; /* the window draws again */
}

bool bs_playback_display_lost(const bs_playback *p) { return p->display.lost; }

/* ---- The mode changed under us (ticket 241) ------------------------------------ */

/* Whether a change of mode is ours to answer: a switch of ours in force, a
 * file playing, paused or held, and the Display there. */
static bool mode_watched(const bs_playback *p)
{
    const struct bs_pb_display *d = &p->display;
    return d->switched && !d->absent && !d->lost && in_session(p);
}

/* The check, with no request in flight and Settle over: at another mode
 * than ours, switch again (check_mode's hold), at most
 * BS_DISPLAY_MODE_RESWITCH_MAX times per file. Each ask counts, a failed
 * one too (ticket 260): every one paused the film. */
static bool mode_check(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    if (!mode_watched(p))
        return false;
    bs_display_mode cur;
    if (!bs_pb_switch_current_mode(core, &cur))
        return false;
    if (same_mode(&cur, &d->to)) {
        BS_LOG_I("display", "%s is at %.3f Hz, the rate we set: nothing to do", d->name, cur.refresh_hz);
        return false;
    }
    if (p->mode_reswitches >= BS_DISPLAY_MODE_RESWITCH_MAX) {
        BS_LOG_W("display", "%s is at %.3f Hz, not %.3f Hz (the mode changed under us), after %d switches again "
                 "for this file: it stays as the system set it, and mpv paces to %.3f Hz",
                 d->name, cur.refresh_hz, d->to.refresh_hz, p->mode_reswitches, cur.refresh_hz);
        const bs_player_port *player = bs_core_ports(core)->player;
        if (player->set_display_fps_override)
            player->set_display_fps_override(player->self, cur.refresh_hz);
        return false;
    }
    bool asked;
    bool changed = check_mode(core, p, true, &asked);
    if (asked)
        p->mode_reswitches++;
    return changed;
}

bool bs_playback_on_display_mode_changed(bs_core *core, bs_playback *p, const char *name,
                                         const bs_display_mode *mode)
{
    struct bs_pb_display *d = &p->display;
    int64_t now = bs_pb_monotonic_now(core);
    BS_LOG_I("display", "Display mode changed: %s is at %dx%d@%.3f Hz at %lld ms", name, mode->width, mode->height,
             mode->refresh_hz, (long long)now);
    if (name[0])
        snprintf(d->name, sizeof d->name, "%s", name);
    if (!mode_watched(p)) {
        BS_LOG_D("display", "no switch of ours in force during playback: left as it is");
        return false;
    }
    if (settling(p, now)) {
        /* Our own change, or the TV/AVR re-locking after it: look again
         * once Settle is over (bs_pb_loss_deadline). */
        if (!p->mode_check_due)
            BS_LOG_I("display", "a request or its Settle hold is under way: the mode is checked once it is over");
        p->mode_check_due = true;
        return false;
    }
    p->mode_check_due = false;
    return mode_check(core, p);
}

/* ---- The grace ------------------------------------------------------------------- */

static int64_t grace_deadline(const bs_playback *p)
{
    const struct bs_pb_display *d = &p->display;
    if (!d->absent || d->lost)
        return -1;
    if (d->grace)
        return d->grace_due_ms;
    /* Ignored during a switch: the grace starts once its Settle is over. */
    return d->pending == BS_PB_DISPLAY_IDLE ? d->settled_ms : -1;
}

int64_t bs_pb_loss_deadline(const bs_playback *p)
{
    int64_t due = grace_deadline(p);
    /* A change of mode put off (ticket 241): once the answer is in and
     * Settle is over. */
    if (p->mode_check_due && p->display.pending == BS_PB_DISPLAY_IDLE)
        due = bs_pb_min_deadline(due, p->display.settled_ms);
    return due;
}

/* A change of mode put off until Settle was over (ticket 241). */
static bool mode_check_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    if (!p->mode_check_due || settling(p, now_ms))
        return false;
    p->mode_check_due = false;
    BS_LOG_I("display", "Settle is over: checking the mode that changed during it");
    return mode_check(core, p);
}

void bs_pb_loss_settle_started(bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    if (!d->absent || d->lost || !d->grace)
        return;
    /* A removal from before the change: its blips are expected now, so the
     * grace waits for Settle, as for a removal during the change (PB-13). */
    BS_LOG_I("display", "%s is still gone, and our change was just applied: the grace waits for Settle", d->name);
    d->grace = false;
}

bool bs_pb_loss_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    struct bs_pb_display *d = &p->display;
    if (mode_check_tick(core, p, now_ms))
        return true; /* the Display is there (mode_watched): no grace runs */
    if (!d->absent || d->lost)
        return false;
    if (!d->grace) {
        if (settling(p, now_ms))
            return false;
        BS_LOG_I("display", "%s is still gone after the switch settled: the %d ms grace starts", d->name,
                 BS_DISPLAY_LOSS_GRACE_MS);
        d->grace = true;
        d->grace_due_ms = now_ms + BS_DISPLAY_LOSS_GRACE_MS;
        return false;
    }
    if (now_ms < d->grace_due_ms)
        return false;
    lose(core, p, now_ms);
    return true;
}

/* ---- Starting and resuming ---------------------------------------------------- */

bool bs_pb_loss_on_loaded(bs_core *core, bs_playback *p)
{
    if (!p->display.lost)
        return false;
    char why[sizeof p->display.name + 64];
    snprintf(why, sizeof why, "the Display is gone (%s), at the first frame; nothing switched", p->display.name);
    p->loss_paused = true;
    bs_pb_pause_unstarted(core, p, why);
    return true;
}

bool bs_pb_loss_resume(bs_core *core, bs_playback *p)
{
    if (!p->loss_paused || p->display.switched || p->phase != BS_PLAYBACK_PAUSED || !p->loaded)
        return false;
    p->loss_paused = false;
    BS_LOG_I("display", "play after the Display was lost: the play-start switch runs again");
    /* The Resume Point was saved on the pause; the overlay goes with the
     * hold (bs_pb_begin_playing starts it again). */
    p->save_due_ms = -1;
    bs_pb_switch_decide(core, p);
    return true;
}
