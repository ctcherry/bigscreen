/*
 * The Playback Controller's display mode switch and hold (ticket 10; spec
 * modules 12 "Starting" and 14). See playback.h for the flow and
 * core/display_rules.h for the rates and delays.
 *
 * At most one display request is in flight. The display state (what
 * bigscreen changed, what is pending, when the TV/AVR has settled) lives in
 * p->display, which outlives sessions: an answer may arrive after the
 * session that asked has ended, and a new session that starts while the TV
 * is still re-locking after the last restore holds until it has.
 */
#include <stdio.h>
#include <stdlib.h>

#include "core/core_internal.h"
#include "core/display_rules.h"
#include "core/library.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/playback_internal.h"
#include "core/tunables.h"
#include "core/util.h"

static const bs_display_port *display_port(const bs_core *core) { return bs_core_ports(core)->display; }

static bool current_mode(const bs_core *core, bs_display_mode *out)
{
    const bs_display_port *d = display_port(core);
    return d && d->current_mode && d->current_mode(d->self, out) && out->refresh_hz > 0;
}

bool bs_pb_switch_current_mode(const bs_core *core, bs_display_mode *out) { return current_mode(core, out); }

/* ---- The hold screen's art ------------------------------------------------ */

void bs_pb_switch_on_play(bs_core *core, bs_playback *p)
{
    if (p->kind == BS_SUBJECT_EPISODE) {
        /* An Episode holds (and ends, ticket 14) over its Series' art. */
        bs_library_series series = {0};
        bs_library_series_details details = {0};
        char *series_key = bs_library_series_key_of(p->key);
        if (series_key && bs_library_series_get(bs_core_library_db(core), series_key, &series, &details)) {
            p->hold_images[BS_IMAGE_POSTER] = series.poster ? bs_xstrdup(series.poster) : NULL;
            p->hold_images[BS_IMAGE_FANART] = series.fanart ? bs_xstrdup(series.fanart) : NULL;
            p->hold_images[BS_IMAGE_CLEARLOGO] = series.clearlogo ? bs_xstrdup(series.clearlogo) : NULL;
        }
        free(series_key);
        bs_library_series_free(&series);
        bs_library_series_details_clear(&details);
        return;
    }
    bs_library_movie movie = {0};
    bs_library_movie_details details = {0};
    if (bs_library_movie_get(bs_core_library_db(core), p->key, &movie, &details)) {
        p->hold_images[BS_IMAGE_POSTER] = movie.poster ? bs_xstrdup(movie.poster) : NULL;
        p->hold_images[BS_IMAGE_FANART] = movie.fanart ? bs_xstrdup(movie.fanart) : NULL;
        p->hold_images[BS_IMAGE_CLEARLOGO] = movie.clearlogo ? bs_xstrdup(movie.clearlogo) : NULL;
    }
    bs_library_movie_free(&movie);
    bs_library_movie_details_clear(&details);
}

void bs_pb_switch_clear(bs_playback *p)
{
    for (int i = 0; i < BS_IMAGE_ROLE_COUNT; i++) {
        free(p->hold_images[i]);
        p->hold_images[i] = NULL;
    }
}

void bs_pb_switch_build_model(const bs_playback *p, bs_screen_model *model)
{
    if (!p->active || p->phase == BS_PLAYBACK_MESSAGE)
        return;
    /* The information area carries the art the hold screen draws (and the
     * fade from it into the video). */
    bs_model_info *info = bs_model_set_info(model, p->kind ? p->kind : BS_SUBJECT_MOVIE, p->key, p->title);
    for (int i = 0; i < BS_IMAGE_ROLE_COUNT; i++)
        bs_model_info_set_image(info, (bs_image_role)i, p->hold_images[i]);
}

/* ---- Starting ------------------------------------------------------------- */

/* Audio and video start together, at the display's rate as it is now. */
static void start_playing(bs_core *core, bs_playback *p)
{
    if (bs_pb_loss_hold_over(core, p))
        return; /* a re-switch's hold (ticket 17): carry on as before it */
    p->hold_waiting = false;
    p->hold_due_ms = -1;
    bs_display_mode mode;
    const bs_player_port *player = bs_core_ports(core)->player;
    if (current_mode(core, &mode)) {
        if (player->set_display_fps_override)
            player->set_display_fps_override(player->self, mode.refresh_hz);
    } else {
        BS_LOG_D("display", "the display's rate is unknown: mpv measures it itself");
    }
    bs_pb_begin_playing(core, p);
    /* Playing again after a Display loss (ticket 17): a Next Episode
     * countdown held by the pause carries on. */
    bs_pb_autoplay_paused_changed(core, p);
}

/* Holds paused until `due_ms` (monotonic), then starts. */
static void hold_until(bs_core *core, bs_playback *p, int64_t due_ms)
{
    p->phase = BS_PLAYBACK_HOLD;
    p->hold_waiting = false;
    p->hold_due_ms = due_ms;
}

/* Holds until the compositor answers. A compositor that never answers
 * mustn't hold forever: after BS_DISPLAY_ANSWER_TIMEOUT_MS bigscreen plays
 * at the current rate (hold_due_ms is that safety deadline while waiting). */
static void hold_waiting(bs_core *core, bs_playback *p)
{
    p->phase = BS_PLAYBACK_HOLD;
    p->hold_waiting = true;
    p->hold_due_ms = bs_pb_monotonic_now(core) + BS_DISPLAY_ANSWER_TIMEOUT_MS;
}

void bs_pb_switch_hold_waiting(bs_core *core, bs_playback *p) { hold_waiting(core, p); }

/* No switch: start now, or once the TV/AVR has settled after our last
 * change (a restore moments ago). */
static void start_at_current_rate(bs_core *core, bs_playback *p, const char *why)
{
    int64_t now = bs_pb_monotonic_now(core);
    if (now < p->display.settled_ms) {
        BS_LOG_I("display", "no switch (%s); holding %lld ms more while the TV re-locks after the last change", why,
                 (long long)(p->display.settled_ms - now));
        hold_until(core, p, p->display.settled_ms);
        return;
    }
    BS_LOG_I("display", "no switch: %s", why);
    start_playing(core, p);
}

/* Decides, once the frame rate is known and no request is in flight. */
static void decide(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    if (d->pending != BS_PB_DISPLAY_IDLE) {
        /* The last session's restore is still being answered. */
        hold_waiting(core, p);
        return;
    }
    const bs_config *config = bs_core_config(core);
    bs_display_mode cur;
    if (!current_mode(core, &cur)) {
        start_at_current_rate(core, p, "this display can't switch");
        return;
    }
    if (!config->playback.refresh_rate_switching) {
        start_at_current_rate(core, p, "refresh_rate_switching is off");
        return;
    }
    if (p->content_fps <= 0) {
        start_at_current_rate(core, p, "the frame rate is unknown");
        return;
    }
    double target = bs_display_switch_target(cur.refresh_hz, p->content_fps);
    if (target <= 0) {
        char why[96];
        snprintf(why, sizeof why, "%.3f fps %s %.3f Hz", p->content_fps,
                 bs_display_rate_matches(cur.refresh_hz, p->content_fps) ? "already matches" : "has no better rate than",
                 cur.refresh_hz);
        start_at_current_rate(core, p, why);
        return;
    }
    const bs_display_port *port = display_port(core);
    bs_display_mode want = {.width = cur.width, .height = cur.height, .refresh_hz = target};
    if (!port->request_mode || !port->request_mode(port->self, &want)) {
        BS_LOG_W("display", "couldn't ask for %dx%d@%.3f Hz for %.3f fps: playing at %.3f Hz", want.width,
                 want.height, target, p->content_fps, cur.refresh_hz);
        start_at_current_rate(core, p, "the switch couldn't be asked for");
        return;
    }
    BS_LOG_I("display", "%.3f fps: switching %dx%d@%.3f Hz to %.3f Hz", p->content_fps, cur.width, cur.height,
             cur.refresh_hz, target);
    d->switched_before = d->switched;
    if (!d->switched)
        d->original = cur;
    d->switched = true;
    d->pending = BS_PB_DISPLAY_SWITCHING;
    d->from = cur;
    d->to = want;
    hold_waiting(core, p);
}

void bs_pb_switch_decide(bs_core *core, bs_playback *p) { decide(core, p); }

void bs_pb_switch_on_loaded(bs_core *core, bs_playback *p, double fps)
{
    p->content_fps = fps > 0 ? fps : 0;
    if (bs_pb_loss_on_loaded(core, p))
        return; /* the Display is lost (ticket 17): no switch, paused */
    decide(core, p);
}

/* ---- Answers -------------------------------------------------------------- */

static void ask_restore(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    const bs_display_port *port = display_port(core);
    bs_display_mode now = d->to;
    bs_display_mode cur;
    if (current_mode(core, &cur))
        now = cur;
    bool asked = port && port->restore_mode && port->restore_mode(port->self, &d->original);
    if (!asked) {
        BS_LOG_W("display", "couldn't ask to put the display back to %.3f Hz; the marker stays for the next start",
                 d->original.refresh_hz);
        d->switched = false;
        return;
    }
    BS_LOG_I("display", "putting the display back: %.3f Hz to %.3f Hz", now.refresh_hz, d->original.refresh_hz);
    d->pending = BS_PB_DISPLAY_RESTORING;
    d->from = now;
    d->to = d->original;
}

bool bs_playback_on_display_result(bs_core *core, bs_playback *p, bool applied)
{
    struct bs_pb_display *d = &p->display;
    int pending = d->pending;
    d->pending = BS_PB_DISPLAY_IDLE;
    int64_t now = bs_pb_monotonic_now(core);
    const bs_config *config = bs_core_config(core);
    bool waiting = p->active && p->phase == BS_PLAYBACK_HOLD && p->hold_waiting;

    if (pending == BS_PB_DISPLAY_SWITCHING) {
        if (applied) {
            int64_t delay = bs_display_relock_delay_ms(d->from.refresh_hz, d->to.refresh_hz, &config->playback);
            d->settled_ms = now + delay;
            BS_LOG_I("display", "applied %.3f Hz; holding %lld ms for the TV/AVR to re-lock", d->to.refresh_hz,
                     (long long)delay);
        } else {
            d->switched = d->switched_before;
            /* Neutral on every OS: the adapter's line before ("switch
             * failed: ...") gives the compositor's or Windows' reason. */
            BS_LOG_W("display", "couldn't switch to %.3f Hz: playing at %.3f Hz", d->to.refresh_hz,
                     d->from.refresh_hz);
        }
        if (d->restore_when_answered) {
            d->restore_when_answered = false;
            if (d->switched)
                ask_restore(core, p);
            return false;
        }
        if (!waiting) {
            /* A late answer after the safety timeout: the film is already
             * playing, so tell mpv the rate it now runs at. */
            const bs_player_port *player = bs_core_ports(core)->player;
            if (applied && p->active && (p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED) &&
                player->set_display_fps_override)
                player->set_display_fps_override(player->self, d->to.refresh_hz);
            return false;
        }
        if (applied)
            hold_until(core, p, d->settled_ms);
        else
            start_at_current_rate(core, p, "the switch failed");
        return true;
    }
    if (pending == BS_PB_DISPLAY_RESTORING) {
        d->switched = false;
        if (applied) {
            int64_t delay = bs_display_relock_delay_ms(d->from.refresh_hz, d->to.refresh_hz, &config->playback);
            d->settled_ms = now + delay;
            BS_LOG_I("display", "put back to %.3f Hz", d->to.refresh_hz);
        } else {
            BS_LOG_W("display", "couldn't put the display back to %.3f Hz; the marker stays for "
                     "the next start", d->to.refresh_hz);
        }
        if (!waiting)
            return false;
        decide(core, p); /* the next session was waiting for this */
        return true;
    }
    BS_LOG_D("display", "display mode %s with nothing asked: ignored", applied ? "applied" : "failed");
    return false;
}

/* ---- The hold ending, and the end of the session --------------------------- */

bool bs_pb_switch_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    if (!p->active || p->phase != BS_PLAYBACK_HOLD || p->hold_due_ms < 0 || now_ms < p->hold_due_ms)
        return false;
    if (p->hold_waiting) {
        /* No answer: play at the rate the display has. A late answer is
         * still handled (the display state outlives the hold). */
        BS_LOG_W("display", "no answer from the compositor in %d ms: playing at the current rate",
                 BS_DISPLAY_ANSWER_TIMEOUT_MS);
        start_playing(core, p);
        return true;
    }
    if (!p->reswitch_hold)
        BS_LOG_I("display", "the hold is over: audio and video start");
    start_playing(core, p);
    return true;
}

int64_t bs_pb_switch_deadline(const bs_playback *p)
{
    if (!p->active || p->phase != BS_PLAYBACK_HOLD)
        return -1;
    return p->hold_due_ms;
}

void bs_pb_switch_restore(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    if (d->pending == BS_PB_DISPLAY_SWITCHING) {
        d->restore_when_answered = true; /* asked again once the switch is answered */
        return;
    }
    if (d->pending == BS_PB_DISPLAY_RESTORING || !d->switched)
        return;
    ask_restore(core, p);
}

bool bs_playback_holding(const bs_playback *p) { return p->active && p->phase == BS_PLAYBACK_HOLD; }
