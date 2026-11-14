/*
 * Not presenting (UL-3): the loop tells the core when it can show nothing
 * (a frame callback unanswered, a hidden or minimised window, a display
 * that is off) and when it can again. After a grace a playing film pauses,
 * as Display loss pauses it (playback_loss.c), so it is not played to its
 * end unseen, marked Watched and Auto-played on. See playback.h for the
 * rules.
 *
 * The state lives in p->presenting, which outlives sessions: the output
 * can stop between films too, and a film started then comes up paused.
 * Independent of Display loss: neither undoes the other. Timing is the
 * Clock's.
 */
#include <stdio.h>

#include "core/core_internal.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/playback_internal.h"
#include "core/tunables.h"

/* A switch or restore in flight, or its Settle: the output may well stop
 * presenting while the TV re-locks, and that doesn't count (as for Display
 * loss's removals). */
static bool settling(const bs_playback *p, int64_t now)
{
    return p->display.pending != BS_PB_DISPLAY_IDLE || now < p->display.settled_ms;
}

static void start_grace(bs_playback *p, int64_t now)
{
    p->presenting.grace = true;
    p->presenting.grace_due_ms = now + BS_NOT_PRESENTING_GRACE_MS;
}

bool bs_playback_on_not_presenting(bs_core *core, bs_playback *p, const char *why)
{
    struct bs_pb_presenting *s = &p->presenting;
    int64_t now = bs_pb_monotonic_now(core);
    s->why = why;
    if (s->stopped) {
        if (s->back_pending) {
            /* Back for less than BS_PRESENTING_AGAIN_MS: it didn't count,
             * and the grace carries on from where it was. */
            BS_LOG_I("playback", "not presenting again (%s) %lld ms after it came back: still counting from %lld ms",
                     why, (long long)(now - (s->back_due_ms - BS_PRESENTING_AGAIN_MS)), (long long)s->stopped_since_ms);
            s->back_pending = false;
        }
        return false;
    }
    s->stopped = true;
    s->back_pending = false;
    s->away = false;
    s->stopped_since_ms = now;
    if (settling(p, now)) {
        BS_LOG_I("playback", "the output isn't presenting (%s) during a mode change or its Settle: the grace "
                 "waits for it", why);
        s->grace = false;
        return false;
    }
    BS_LOG_I("playback", "the output isn't presenting (%s): a playing film pauses in %d ms", why,
             BS_NOT_PRESENTING_GRACE_MS);
    start_grace(p, now);
    return false;
}

bool bs_playback_on_presenting(bs_core *core, bs_playback *p)
{
    struct bs_pb_presenting *s = &p->presenting;
    if (!s->stopped || s->back_pending)
        return false;
    int64_t now = bs_pb_monotonic_now(core);
    s->back_pending = true;
    s->back_due_ms = now + BS_PRESENTING_AGAIN_MS;
    return false;
}

int64_t bs_pb_presenting_deadline(const bs_playback *p)
{
    const struct bs_pb_presenting *s = &p->presenting;
    if (!s->stopped)
        return -1;
    if (s->back_pending)
        return s->back_due_ms;
    if (s->away)
        return -1;
    if (s->grace)
        return s->grace_due_ms;
    /* Waiting for a mode change: the grace starts once its Settle is over. */
    return p->display.pending == BS_PB_DISPLAY_IDLE ? p->display.settled_ms : -1;
}

/* Presenting has lasted BS_PRESENTING_AGAIN_MS. Nothing resumes by itself;
 * a file waiting for it starts. */
static bool back(bs_core *core, bs_playback *p, int64_t now)
{
    struct bs_pb_presenting *s = &p->presenting;
    bool was_away = s->away;
    BS_LOG_I("playback", "the output is presenting again, after %lld ms", (long long)(now - s->stopped_since_ms));
    *s = (struct bs_pb_presenting){0};
    if (!p->active)
        return false;
    if (p->phase == BS_PLAYBACK_HOLD && p->start_waits_presenting) {
        p->start_waits_presenting = false;
        if (p->hold_due_ms >= 0) {
            /* A switch asked meanwhile (a Display back at another rate,
             * ticket 233) owns the hold: its answer and Settle come first,
             * then bs_pb_switch_tick starts the file, which presents now. */
            BS_LOG_I("playback", "the waiting file starts once the mode change and its Settle are over");
            return false;
        }
        BS_LOG_I("playback", "the waiting file starts");
        bs_pb_switch_start_now(core, p);
        return true;
    }
    if (was_away && p->phase == BS_PLAYBACK_PAUSED) {
        bs_pb_overlay_paused_changed(core, p); /* the overlay, up and undimmed */
        return true;
    }
    return false;
}

/* The grace is over with the output still not presenting: pause what
 * plays. Made once per stop, so Play pressed after it plays on. */
static bool away(bs_core *core, bs_playback *p, int64_t now)
{
    struct bs_pb_presenting *s = &p->presenting;
    s->grace = false;
    s->away = true;
    BS_LOG_I("playback", "not presenting for %lld ms (%s)", (long long)(now - s->stopped_since_ms),
             s->why ? s->why : "?");
    if (!p->active)
        return false;
    const bs_player_port *player = bs_core_ports(core)->player;
    char why[160];
    switch (p->phase) {
    case BS_PLAYBACK_PLAYING:
        snprintf(why, sizeof why, "nobody can see the picture (%s)", s->why ? s->why : "?");
        player->set_pause(player->self, true);
        bs_pb_set_paused(core, p, true, why); /* saves the Resume Point, the overlay comes up */
        return true;
    case BS_PLAYBACK_HOLD:
        if (p->start_waits_presenting) {
            snprintf(why, sizeof why, "nobody can see the picture (%s), at the first frame", s->why ? s->why : "?");
            bs_pb_pause_unstarted(core, p, why);
            return true;
        }
        if (p->reswitch_hold && !p->reswitch_paused) {
            BS_LOG_I("playback", "nobody can see %s: the re-switch hold ends paused", p->key);
            p->reswitch_paused = true;
        }
        return false; /* a first start's hold: start_playing asks bs_pb_presenting_start */
    default:
        return false; /* paused, starting, an end screen or a message */
    }
}

bool bs_pb_presenting_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    struct bs_pb_presenting *s = &p->presenting;
    if (!s->stopped)
        return false;
    if (s->back_pending) {
        if (now_ms >= s->back_due_ms)
            return back(core, p, now_ms);
        return false; /* the grace doesn't end while it may be back */
    }
    if (s->away)
        return false;
    if (settling(p, now_ms)) {
        if (s->grace)
            BS_LOG_I("playback", "a mode change began during the not-presenting grace: it waits for its Settle");
        s->grace = false;
        return false;
    }
    if (!s->grace) {
        BS_LOG_I("playback", "still not presenting after the mode change settled: the %d ms grace starts",
                 BS_NOT_PRESENTING_GRACE_MS);
        start_grace(p, now_ms);
        return false;
    }
    if (now_ms < s->grace_due_ms)
        return false;
    return away(core, p, now_ms);
}

bs_pb_start_when bs_pb_presenting_start(const bs_playback *p)
{
    const struct bs_pb_presenting *s = &p->presenting;
    if (p->begun || !s->stopped)
        return BS_PB_START_NOW; /* a resume (after a Display loss's switch), or it presents */
    if (s->away)
        return BS_PB_START_PAUSED;
    if (p->chain.autoplays > 0)
        return BS_PB_START_WAIT; /* an Episode never auto-starts unseen */
    return BS_PB_START_NOW; /* started by hand inside the grace: the grace pauses it if it must */
}
