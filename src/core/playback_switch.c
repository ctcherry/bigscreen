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
#include <math.h>
#include <stdint.h>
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

/* The same size and rate, as playback_loss.c compares them (within
 * BS_DISPLAY_RATE_LOOSE of b's rate). */
static bool same_mode(const bs_display_mode *a, const bs_display_mode *b)
{
    return a->width == b->width && a->height == b->height &&
           fabs(a->refresh_hz - b->refresh_hz) <= b->refresh_hz * BS_DISPLAY_RATE_LOOSE;
}

/* ---- The Display's HDR (HDR output's ticket 03, ADR 0014) ------------------ */

static const char *hdr_word(bs_display_hdr h) { return h == BS_DISPLAY_HDR_ON ? "on" : "off"; }

/* The HDR this session wants the Display in: ON for an HDR file the
 * window can send as HDR (at the first frame, the Player's hdr_offer;
 * before it, the catalog's dynamic range), unless the title's HDR item is
 * off; back to the original for anything else, where bigscreen turned it
 * on; KEEP when it doesn't care or can't tell yet. Never turns off an HDR
 * the Household had on. */
static bs_display_hdr hdr_wanted(const bs_core *core, const bs_playback *p, const bs_display_mode *cur,
                                 bool first_frame)
{
    const bs_config *config = bs_core_config(core);
    const struct bs_pb_display *d = &p->display;
    if (!config->playback.hdr_switching || !config->playback.hdr_output || !cur->hdr_capable ||
        cur->hdr == BS_DISPLAY_HDR_KEEP)
        return BS_DISPLAY_HDR_KEEP;
    int hdr_file = first_frame ? (p->hdr_offer ? 1 : 0) : p->file_hdr;
    if (!first_frame && hdr_file == 1 && d->hdr_unable)
        hdr_file = -1; /* this window couldn't send it last time: the first frame decides */
    if (hdr_file < 0)
        return BS_DISPLAY_HDR_KEEP;
    if (hdr_file == 1 && p->hdr_on)
        return BS_DISPLAY_HDR_ON;
    /* SDR (or the title's HDR off): put back what we turned on. */
    if (d->switched && d->hdr_ours && d->original.hdr == BS_DISPLAY_HDR_OFF)
        return BS_DISPLAY_HDR_OFF;
    return BS_DISPLAY_HDR_KEEP;
}

/* The change to ask for: hdr_wanted, unless the Display is already so. */
static bs_display_hdr hdr_change(const bs_core *core, const bs_playback *p, const bs_display_mode *cur,
                                 bool first_frame)
{
    bs_display_hdr want = hdr_wanted(core, p, cur, first_frame);
    return want != BS_DISPLAY_HDR_KEEP && want != cur->hdr ? want : BS_DISPLAY_HDR_KEEP;
}

/* How long the TV/AVR takes to re-lock after the change in flight: by the
 * rates, and at least relock_delay_hdr when HDR changed too (the TV
 * switches picture modes and the AVR re-locks its audio; ticket 03). */
static int64_t relock_ms(const struct bs_pb_display *d, const bs_playback_config *config)
{
    int64_t ms = bs_display_relock_delay_ms(d->from.refresh_hz, d->to.refresh_hz, config);
    if (d->from.hdr && d->to.hdr && d->from.hdr != d->to.hdr && config->relock_delay_hdr_ms > ms)
        ms = config->relock_delay_hdr_ms;
    return ms;
}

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

static void ask_restore(bs_core *core, bs_playback *p);
static void decide(bs_core *core, bs_playback *p);
static void enter_hold(bs_core *core, bs_playback *p);
static void early_switch(bs_core *core, bs_playback *p, double catalog_fps);

/* ---- The audio device across mode changes (ticket 52) ---------------------- */

/* With PipeWire the HDMI PCM stays open and running for a while after the
 * last stream stops (WirePlumber suspends an idle sink after 5 s), and a
 * mode change retrains the HDMI link and renegotiates the ELD. linuxbox's
 * channel shift came after many changes made with it running. With the
 * Player's audio_release_ms > 0 (BIGSCREEN_EXP_AUDIO_AFTER_HOLD), no change
 * is asked while the device may be open. mpv loaded paused keeps the device
 * closed (measured: its stream stays inactive until `pause no`), so the
 * hold itself needs nothing.
 *
 * Ticket 52c: with the Player's release_audio, every mode change first asks
 * it to close the device (it suspends the idle sinks once mpv's audio
 * output has closed, in about 15 to 35 ms on pipewire-pulse) and goes ahead
 * on the answer. audio_release_ms stays as the cap on that wait, and as the
 * rule when the answer is "couldn't" (not pipewire-pulse) or there is no
 * release_audio: no change until that long after audio last played. */
static int audio_release_ms(const bs_core *core)
{
    const bs_player_port *player = bs_core_ports(core)->player;
    return player && player->audio_release_ms > 0 ? player->audio_release_ms : 0;
}

static bool can_release(const bs_core *core)
{
    const bs_player_port *player = bs_core_ports(core)->player;
    return audio_release_ms(core) && player->release_audio;
}

void bs_pb_switch_audio_playing(bs_core *core, bs_playback *p, bool playing)
{
    struct bs_pb_display *d = &p->display;
    int release = audio_release_ms(core);
    if (!release)
        return;
    if (playing) {
        d->audio_open_until_ms = INT64_MAX;
        /* The device opens again: a release asked or answered is moot. */
        if (d->release == BS_PB_RELEASE_ASKED)
            d->release_stale = true;
        else
            d->release = BS_PB_RELEASE_NONE;
        return;
    }
    int64_t until = bs_pb_monotonic_now(core) + release;
    if (d->audio_open_until_ms > until)
        d->audio_open_until_ms = until; /* from playing, or a later guess */
}

/* The timer's rule: no change until audio_release_ms after audio last
 * played. */
static bool timer_quiet(const bs_core *core, const bs_playback *p, int64_t *until)
{
    int64_t open_until = p->display.audio_open_until_ms;
    if (open_until <= bs_pb_monotonic_now(core))
        return true;
    *until = open_until;
    return false;
}

/* Whether a mode change may be asked now; else when to look again (the
 * timer, or the cap on the Player's answer). With release_audio this asks
 * the Player to close the device, unless audio is playing. */
static bool audio_quiet(bs_core *core, bs_playback *p, int64_t *until)
{
    struct bs_pb_display *d = &p->display;
    int release = audio_release_ms(core);
    if (!release)
        return true;
    if (!can_release(core))
        return timer_quiet(core, p, until);
    int64_t now = bs_pb_monotonic_now(core);
    switch (d->release) {
    case BS_PB_RELEASE_CLOSED:
        return true;
    case BS_PB_RELEASE_FAILED:
        return timer_quiet(core, p, until);
    case BS_PB_RELEASE_ASKED: {
        int64_t cap = d->release_asked_ms + release;
        /* Audio played since it was asked: its answer won't count, and
         * the cap alone would be too soon. The timer's rule holds too. */
        if (d->release_stale && d->audio_open_until_ms > cap)
            cap = d->audio_open_until_ms;
        if (now >= cap)
            return true; /* no answer: the cap */
        *until = cap;
        return false;
    }
    default:
        break;
    }
    if (d->audio_open_until_ms == INT64_MAX)
        return timer_quiet(core, p, until); /* audio plays: nothing to close yet */
    const bs_player_port *player = bs_core_ports(core)->player;
    d->release = BS_PB_RELEASE_ASKED;
    d->release_stale = false;
    d->release_asked_ms = now;
    BS_LOG_I("display", "asking the Player to close the audio device before the mode change");
    player->release_audio(player->self);
    *until = now + release;
    return false;
}

/* A mode change is asked: the next one asks for a release of its own. A
 * late answer to this one is then ignored. */
static void release_used(bs_playback *p)
{
    p->display.release = BS_PB_RELEASE_NONE;
    p->display.release_stale = false;
}

/* Puts the display back now, or once the audio device has closed. */
static void restore_when_quiet(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    int64_t until = 0;
    if (audio_quiet(core, p, &until)) {
        d->restore_due_ms = 0;
        ask_restore(core, p);
        return;
    }
    d->restore_due_ms = until;
    BS_LOG_I("display", "the display goes back once the audio device has closed (at most %lld ms)",
             (long long)(until - bs_pb_monotonic_now(core)));
}

int64_t bs_pb_switch_restore_deadline(const bs_playback *p)
{
    return p->display.restore_due_ms > 0 ? p->display.restore_due_ms : -1;
}

/* A restore put off is due: unless something since made it moot. */
static void restore_due(bs_core *core, bs_playback *p, int64_t now_ms)
{
    struct bs_pb_display *d = &p->display;
    if (d->restore_due_ms <= 0 || now_ms < d->restore_due_ms)
        return;
    d->restore_due_ms = 0;
    if (d->switched && d->pending == BS_PB_DISPLAY_IDLE)
        ask_restore(core, p);
}

void bs_pb_switch_restore_now(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    if (d->restore_due_ms <= 0)
        return;
    d->restore_due_ms = 0;
    if (d->switched && d->pending == BS_PB_DISPLAY_IDLE)
        ask_restore(core, p);
}

bool bs_pb_switch_on_audio_released(bs_core *core, bs_playback *p, bool closed)
{
    struct bs_pb_display *d = &p->display;
    if (d->release != BS_PB_RELEASE_ASKED) {
        BS_LOG_D("display", "the audio device's release came after the mode change went ahead: ignored");
        return false;
    }
    long long took = (long long)(bs_pb_monotonic_now(core) - d->release_asked_ms);
    if (d->release_stale) {
        BS_LOG_D("display", "the audio device's release came after audio played again: ignored");
        release_used(p);
    } else if (closed) {
        d->release = BS_PB_RELEASE_CLOSED;
        BS_LOG_I("display", "the audio device has closed (%lld ms after asking)", took);
    } else {
        d->release = BS_PB_RELEASE_FAILED;
        int64_t left = d->audio_open_until_ms - bs_pb_monotonic_now(core);
        BS_LOG_W("display", "the Player couldn't close the audio device (answered in %lld ms): %s", took,
                 left > 0 ? "waiting for the timer" : "the timer has run out, going ahead");
    }
    /* Whatever waits for the device goes on, or asks again. */
    bool changed = false;
    if (d->restore_due_ms > 0) {
        int64_t until = 0;
        if (audio_quiet(core, p, &until)) {
            d->restore_due_ms = 0;
            if (d->switched && d->pending == BS_PB_DISPLAY_IDLE)
                ask_restore(core, p);
        } else {
            d->restore_due_ms = until;
        }
    }
    if (p->active && p->phase == BS_PLAYBACK_HOLD && p->quiet_wait) {
        p->quiet_wait = false;
        decide(core, p);
        changed = true;
    }
    if (p->active && p->early_wait_fps > 0) {
        double fps = p->early_wait_fps;
        p->early_wait_fps = 0;
        early_switch(core, p, fps);
    }
    /* Closed, and nothing went ahead on it (the session ended meanwhile,
     * say): a later change asks afresh. ("Couldn't" stays: the timer's rule
     * holds until the next change is asked.) */
    if (d->release == BS_PB_RELEASE_CLOSED)
        release_used(p);
    return changed;
}

/* ---- Starting ------------------------------------------------------------- */

/* Audio and video start together, at the display's rate as it is now. */
static void start_playing(bs_core *core, bs_playback *p)
{
    if (bs_pb_loss_hold_over(core, p))
        return; /* a re-switch's hold (ticket 17): it stays paused until Play (ticket 260) */
    p->hold_waiting = false;
    p->hold_due_ms = -1;
    p->quiet_wait = false;
    bs_display_mode mode;
    const bs_player_port *player = bs_core_ports(core)->player;
    if (current_mode(core, &mode)) {
        if (player->set_display_fps_override)
            player->set_display_fps_override(player->self, mode.refresh_hz);
    } else {
        BS_LOG_D("display", "the display's rate is unknown: mpv measures it itself");
    }
    /* Nobody can see the picture (UL-3): paused at the first frame, or an
     * auto-started file waits for presenting or the grace. */
    switch (bs_pb_presenting_start(p)) {
    case BS_PB_START_PAUSED: {
        char why[160];
        snprintf(why, sizeof why, "nobody can see the picture (%s), at the first frame",
                 p->presenting.why ? p->presenting.why : "?");
        bs_pb_pause_unstarted(core, p, why);
        return;
    }
    case BS_PB_START_WAIT:
        BS_LOG_I("playback", "the output isn't presenting (%s): the next file waits for it",
                 p->presenting.why ? p->presenting.why : "?");
        enter_hold(core, p);
        p->start_waits_presenting = true;
        return;
    case BS_PB_START_NOW:
        break;
    }
    p->begun = true;
    bs_pb_begin_playing(core, p);
    /* Playing again after a Display loss (ticket 17): a Next Episode
     * countdown held by the pause carries on. */
    bs_pb_autoplay_paused_changed(core, p);
}

void bs_pb_switch_start_now(bs_core *core, bs_playback *p) { start_playing(core, p); }

/* The hold takes every key, releases too (screens/playback.c): coming from
 * playing or paused, a seek key or Shift held now would never be let go
 * (PB-11). */
static void enter_hold(bs_core *core, bs_playback *p)
{
    if (p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED)
        bs_pb_overlay_drop_keys(core, p);
    p->phase = BS_PLAYBACK_HOLD;
}

/* Holds paused until `due_ms` (monotonic), then starts. */
static void hold_until(bs_core *core, bs_playback *p, int64_t due_ms)
{
    enter_hold(core, p);
    p->hold_waiting = false;
    p->hold_due_ms = due_ms;
    p->quiet_wait = false;
}

/* Holds until the compositor answers. A compositor that never answers
 * mustn't hold forever: after BS_DISPLAY_ANSWER_TIMEOUT_MS bigscreen plays
 * at the current rate (hold_due_ms is that safety deadline while waiting). */
static void hold_waiting(bs_core *core, bs_playback *p)
{
    enter_hold(core, p);
    p->hold_waiting = true;
    p->hold_due_ms = bs_pb_monotonic_now(core) + BS_DISPLAY_ANSWER_TIMEOUT_MS;
    p->quiet_wait = false;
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

/* Asks the display for `target` Hz (for `fps`), from `cur`, and records the
 * switch in flight. False when it couldn't be asked. */
static bool ask_switch(bs_core *core, bs_playback *p, const bs_display_mode *cur, double target, double fps,
                       bs_display_hdr hdr, const char *note)
{
    struct bs_pb_display *d = &p->display;
    const bs_display_port *port = display_port(core);
    bs_display_mode want = {.width = cur->width, .height = cur->height, .refresh_hz = target, .hdr = hdr};
    if (!port->request_mode)
        return false;
    /* Before asking: on Windows the switch itself runs inside the request
     * (about a second), and the answer's line says how long it took. */
    char hdr_note[24] = "";
    if (hdr != BS_DISPLAY_HDR_KEEP)
        snprintf(hdr_note, sizeof hdr_note, ", HDR %s", hdr_word(hdr));
    if (target == cur->refresh_hz)
        BS_LOG_I("display", "%.3f fps%s: turning HDR %s at %dx%d@%.3f Hz", fps, note, hdr_word(hdr), cur->width,
                 cur->height, cur->refresh_hz);
    else
        BS_LOG_I("display", "%.3f fps%s: switching %dx%d@%.3f Hz to %.3f Hz%s", fps, note, cur->width, cur->height,
                 cur->refresh_hz, target, hdr_note);
    d->asked_ms = bs_pb_monotonic_now(core);
    release_used(p);
    if (!port->request_mode(port->self, &want))
        return false;
    d->switched_before = d->switched;
    if (!d->switched)
        d->original = *cur;
    d->switched = true;
    d->pending = BS_PB_DISPLAY_SWITCHING;
    d->from = *cur;
    d->to = want;
    if (hdr == BS_DISPLAY_HDR_KEEP)
        d->to.hdr = cur->hdr;
    else
        d->hdr_ours = hdr == BS_DISPLAY_HDR_ON;
    return true;
}

/* Asks for `target` Hz for `fps`; when the Display port refuses a rate (it
 * has no such mode), the next that also plays the content evenly, 50 for
 * 25 say (PB-8). The rate asked for, else 0. */
static double ask_switch_or_next(bs_core *core, bs_playback *p, const bs_display_mode *cur, double target,
                                 double fps, bs_display_hdr hdr, const char *note)
{
    double refused[8];
    size_t refused_count = 0;
    if (target <= 0) /* HDR alone, at the rate it has */
        return ask_switch(core, p, cur, cur->refresh_hz, fps, hdr, note) ? cur->refresh_hz : 0;
    while (!ask_switch(core, p, cur, target, fps, hdr, note)) {
        refused[refused_count++] = target;
        double next = refused_count < sizeof refused / sizeof refused[0]
                          ? bs_display_switch_target_except(cur->refresh_hz, fps, refused, refused_count)
                          : 0;
        if (next <= 0)
            return 0;
        BS_LOG_I("display", "couldn't ask for %.3f Hz: %.3f Hz also plays %.3f fps evenly", target, next, fps);
        target = next;
    }
    return target;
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
    bs_display_hdr hdr = hdr_change(core, p, &cur, true);
    double target = 0;
    char why[96] = "";
    if (!config->playback.refresh_rate_switching)
        snprintf(why, sizeof why, "refresh_rate_switching is off");
    else if (p->content_fps <= 0)
        snprintf(why, sizeof why, "the frame rate is unknown");
    else if ((target = bs_display_switch_target(cur.refresh_hz, p->content_fps)) <= 0)
        snprintf(why, sizeof why, "%.3f fps %s %.3f Hz", p->content_fps,
                 bs_display_rate_matches(cur.refresh_hz, p->content_fps) ? "already matches" : "has no better rate than",
                 cur.refresh_hz);
    if (target <= 0 && hdr == BS_DISPLAY_HDR_KEEP) {
        start_at_current_rate(core, p, why);
        return;
    }
    int64_t quiet_at = 0;
    if (!audio_quiet(core, p, &quiet_at)) {
        /* Audio played moments ago: wait for the device to close. */
        BS_LOG_I("display", "%.3f fps: holding %s%lld ms for the audio device to close before switching",
                 p->content_fps, p->display.release == BS_PB_RELEASE_ASKED ? "at most " : "",
                 (long long)(quiet_at - bs_pb_monotonic_now(core)));
        hold_until(core, p, quiet_at);
        p->quiet_wait = true;
        return;
    }
    if (!ask_switch_or_next(core, p, &cur, target, p->content_fps, hdr, "")) {
        BS_LOG_W("display", "couldn't ask for %dx%d@%.3f Hz%s for %.3f fps: playing at %.3f Hz", cur.width,
                 cur.height, target > 0 ? target : cur.refresh_hz,
                 hdr == BS_DISPLAY_HDR_KEEP ? "" : hdr == BS_DISPLAY_HDR_ON ? " with HDR on" : " with HDR off",
                 p->content_fps, cur.refresh_hz);
        start_at_current_rate(core, p, "the switch couldn't be asked for");
        return;
    }
    hold_waiting(core, p);
}

void bs_pb_switch_decide(bs_core *core, bs_playback *p) { decide(core, p); }

/* ---- Switching early, from the catalog's frame rate ------------------------- */

/* Radarr and Sonarr measured the file's frame rate (mediaInfo.videoFps),
 * so the switch needn't wait for mpv's first frame: it is asked while the
 * file loads, and the TV re-locks while mpv opens and decodes. The session
 * stays STARTING (the hold screen shows, mpv is paused); the first frame
 * checks mpv's rate against the catalog's (early_check). Anything that
 * stops an early switch leaves it to the first frame, as before. */
static void early_switch(bs_core *core, bs_playback *p, double catalog_fps)
{
    struct bs_pb_display *d = &p->display;
    if (catalog_fps <= 0 || !p->active || p->phase != BS_PLAYBACK_STARTING || d->pending != BS_PB_DISPLAY_IDLE ||
        d->absent || d->lost)
        return;
    bs_display_mode cur;
    if (!current_mode(core, &cur))
        return;
    double target = bs_core_config(core)->playback.refresh_rate_switching
                        ? bs_display_switch_target(cur.refresh_hz, catalog_fps)
                        : 0;
    bs_display_hdr hdr = hdr_change(core, p, &cur, false);
    if (target <= 0 && hdr == BS_DISPLAY_HDR_KEEP)
        return; /* it matches (or nothing fits): the first frame decides */
    int64_t quiet_at = 0;
    if (!audio_quiet(core, p, &quiet_at)) {
        /* The audio device may still be open. With release_audio the
         * switch waits for the Player's answer (ticket 52c); else the
         * first frame decides, holding until the timer. */
        if (d->release == BS_PB_RELEASE_ASKED)
            p->early_wait_fps = catalog_fps;
        return;
    }
    if (!ask_switch_or_next(core, p, &cur, target, catalog_fps, hdr, " (the catalog's, before the first frame)")) {
        BS_LOG_D("display", "couldn't ask early for %.3f Hz: the first frame decides", target > 0 ? target : cur.refresh_hz);
        return;
    }
    p->early_fps = catalog_fps;
}

void bs_pb_switch_early(bs_core *core, bs_playback *p, double catalog_fps)
{
    p->early_fps = 0;
    p->early_failed = false;
    p->early_wait_fps = 0;
    p->display.restore_due_ms = 0; /* a new session decides the rate (ticket 52) */
    early_switch(core, p, catalog_fps);
}

/* The early switch is answered and the first frame is in: check mpv's
 * rate (content_fps) against it. Agreeing, hold until the TV has
 * re-locked; disagreeing, end where switching at the first frame would
 * have: another rate, or the original mode back. */
static void early_check(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    double catalog = p->early_fps;
    bool failed = p->early_failed;
    p->early_fps = 0;
    p->early_failed = false;
    if (failed) {
        start_at_current_rate(core, p, "the switch failed");
        return;
    }
    bs_display_mode cur;
    if (!d->switched || !current_mode(core, &cur)) {
        decide(core, p); /* lost and back, or the like: decide afresh */
        return;
    }
    bool rates = bs_core_config(core)->playback.refresh_rate_switching;
    bs_display_hdr hdr_want = hdr_wanted(core, p, &cur, true);
    bool hdr_kept = hdr_want == BS_DISPLAY_HDR_ON && d->original.hdr == BS_DISPLAY_HDR_OFF;
    if (p->file_hdr == 1 && !p->hdr_offer && p->hdr_on && !d->hdr_unable) {
        BS_LOG_I("hdr", "the catalog says HDR, but this window can't send it: no early HDR from now on");
        d->hdr_unable = true;
    }
    if ((!rates || bs_display_switch_target(d->original.refresh_hz, p->content_fps) <= 0) &&
        !same_mode(&cur, &d->original) && !hdr_kept) {
        /* Neither the rate nor HDR is wanted any more: all of it back. */
        BS_LOG_I("display", "mpv's frame rate is %.3f fps, not the catalog's %.3f: putting the display back",
                 p->content_fps, catalog);
        ask_restore(core, p);
        if (d->pending == BS_PB_DISPLAY_RESTORING)
            hold_waiting(core, p); /* its answer decides again (bs_playback_on_display_result) */
        else
            start_at_current_rate(core, p, "the display couldn't be put back");
        return;
    }
    if (rates && !bs_display_rate_matches(cur.refresh_hz, p->content_fps) &&
        bs_display_switch_target(cur.refresh_hz, p->content_fps) > 0) {
        BS_LOG_I("display", "mpv's frame rate is %.3f fps, not the catalog's %.3f: switching again", p->content_fps,
                 catalog);
        decide(core, p);
        return;
    }
    if (hdr_change(core, p, &cur, true) != BS_DISPLAY_HDR_KEEP) {
        BS_LOG_I("hdr", "the first frame wants the display's HDR %s", hdr_word(hdr_want));
        decide(core, p); /* the rate is right: HDR alone */
        return;
    }
    char why[64];
    snprintf(why, sizeof why, "mpv's %.3f fps matches the early switch", p->content_fps);
    start_at_current_rate(core, p, why);
}

void bs_pb_switch_on_loaded(bs_core *core, bs_playback *p, double fps)
{
    p->early_wait_fps = 0; /* still waiting for the audio device: the first frame decides */
    p->content_fps = fps > 0 ? fps : 0;
    if (p->early_fps > 0 && p->content_fps <= 0)
        p->content_fps = p->early_fps; /* mpv can't tell: the catalog's stands */
    if (bs_pb_loss_on_loaded(core, p)) {
        p->early_fps = 0;
        return; /* the Display is lost (ticket 17): no switch, paused */
    }
    if (p->early_fps <= 0) {
        decide(core, p);
        return;
    }
    if (p->display.pending == BS_PB_DISPLAY_SWITCHING) {
        hold_waiting(core, p); /* the early switch's answer checks it */
        return;
    }
    early_check(core, p);
}

/* ---- Answers -------------------------------------------------------------- */

static void ask_restore(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    const bs_display_port *port = display_port(core);
    bs_display_mode now = d->to;
    bs_display_mode cur;
    bool have_cur = current_mode(core, &cur);
    if (have_cur)
        now = cur;
    if (!port || !port->restore_mode) {
        BS_LOG_W("display", "couldn't ask to put the display back to %.3f Hz; the marker stays for the next start",
                 d->original.refresh_hz);
        d->switched = false;
        return;
    }
    if (have_cur && !same_mode(&cur, &d->to)) {
        /* Not at the mode we set (ticket 242): something else changed it,
         * so say so rather than "from" a rate we didn't set. */
        BS_LOG_I("display", "putting the display back to %.3f Hz (it is at %.3f Hz%s, not the %.3f Hz we set)",
                 d->original.refresh_hz, cur.refresh_hz, same_mode(&cur, &d->original) ? " already" : "",
                 d->to.refresh_hz);
    } else {
        BS_LOG_I("display", "putting the display back: %.3f Hz to %.3f Hz%s", now.refresh_hz, d->original.refresh_hz,
                 d->hdr_ours && d->original.hdr == BS_DISPLAY_HDR_OFF && now.hdr == BS_DISPLAY_HDR_ON ? ", HDR off" : "");
    }
    d->asked_ms = bs_pb_monotonic_now(core);
    release_used(p);
    /* HDR back only where it differs (ticket 03). */
    bs_display_mode back = d->original;
    if ((have_cur && cur.hdr == back.hdr) || !d->hdr_ours)
        back.hdr = BS_DISPLAY_HDR_KEEP; /* only HDR we turned on goes back */
    d->hdr_ours = false;
    if (!port->restore_mode(port->self, &back)) {
        BS_LOG_W("display", "couldn't ask to put the display back to %.3f Hz; the marker stays for the next start",
                 d->original.refresh_hz);
        d->switched = false;
        return;
    }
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
    long long took = (long long)(now - d->asked_ms); /* since it was asked, the change included */
    const bs_config *config = bs_core_config(core);
    bool waiting = p->active && p->phase == BS_PLAYBACK_HOLD && p->hold_waiting;

    if (pending == BS_PB_DISPLAY_SWITCHING) {
        if (!applied && p->early_fps > 0)
            p->early_failed = true; /* the first frame plays at the current rate */
        if (applied) {
            int64_t delay = relock_ms(d, &config->playback);
            d->settled_ms = now + delay;
            bs_pb_loss_settle_started(p);
            BS_LOG_I("display", "applied %.3f Hz in %lld ms; holding %lld ms for the TV/AVR to re-lock",
                     d->to.refresh_hz, took, (long long)delay);
        } else {
            d->switched = d->switched_before;
            /* Neutral on every OS: the adapter's line before ("switch
             * failed: ...") gives the compositor's or Windows' reason. */
            BS_LOG_W("display", "couldn't switch to %.3f Hz (answered in %lld ms): %s at %.3f Hz",
                     d->to.refresh_hz, took, p->active && p->reswitch_hold ? "stays paused" : "playing",
                     d->from.refresh_hz);
        }
        if (d->restore_when_answered) {
            d->restore_when_answered = false;
            if (d->switched)
                restore_when_quiet(core, p);
            /* PB-12: a next session waiting on this answer, with nothing
             * now asked (no restore was needed, or it couldn't be asked),
             * decides at once. */
            if (!waiting || d->pending != BS_PB_DISPLAY_IDLE)
                return false;
            decide(core, p);
            return true;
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
        if (p->early_fps > 0)
            early_check(core, p); /* the first frame came while it was in flight */
        else if (applied)
            hold_until(core, p, d->settled_ms);
        else
            start_at_current_rate(core, p, "the switch failed");
        return true;
    }
    if (pending == BS_PB_DISPLAY_RESTORING) {
        d->switched = false;
        if (applied) {
            int64_t delay = relock_ms(d, &config->playback);
            d->settled_ms = now + delay;
            bs_pb_loss_settle_started(p);
            BS_LOG_I("display", "put back to %.3f Hz in %lld ms", d->to.refresh_hz, took);
        } else {
            BS_LOG_W("display", "couldn't put the display back to %.3f Hz (answered in %lld ms); the marker stays "
                     "for the next start", d->to.refresh_hz, took);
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

/* The answer didn't come in time: the request is dropped (its answer, if
 * one ever comes, isn't delivered), so later Plays don't each wait for it
 * (PB-12). What was switched counts as switched: the end of the session
 * puts the original mode back. */
static void forget_unanswered(bs_core *core, bs_playback *p)
{
    struct bs_pb_display *d = &p->display;
    if (d->pending == BS_PB_DISPLAY_IDLE)
        return;
    BS_LOG_I("display", "the %s in flight is forgotten", d->pending == BS_PB_DISPLAY_SWITCHING ? "switch" : "restore");
    const bs_display_port *port = display_port(core);
    if (port && port->forget)
        port->forget(port->self);
    d->pending = BS_PB_DISPLAY_IDLE;
    d->restore_when_answered = false; /* the session that wanted it is over; this one puts it back */
}

bool bs_pb_switch_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    restore_due(core, p, now_ms); /* also between sessions (ticket 52) */
    if (!p->active || p->phase != BS_PLAYBACK_HOLD || p->hold_due_ms < 0 || now_ms < p->hold_due_ms)
        return false;
    if (p->quiet_wait) {
        p->quiet_wait = false;
        decide(core, p); /* the audio device has closed */
        return true;
    }
    if (p->hold_waiting) {
        /* No answer: play at the rate the display has. A late answer is
         * still handled (the display state outlives the hold). */
        BS_LOG_W("display", "no answer from the compositor in %d ms: %s at the current rate",
                 BS_DISPLAY_ANSWER_TIMEOUT_MS, p->reswitch_hold ? "the re-switch hold ends" : "playing");
        forget_unanswered(core, p);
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
    bs_pb_switch_audio_playing(core, p, false); /* a restore ends the session's audio (ticket 52) */
    if (d->pending == BS_PB_DISPLAY_SWITCHING) {
        d->restore_when_answered = true; /* asked again once the switch is answered */
        return;
    }
    if (d->pending == BS_PB_DISPLAY_RESTORING || !d->switched)
        return;
    restore_when_quiet(core, p);
}

bool bs_playback_holding(const bs_playback *p) { return p->active && p->phase == BS_PLAYBACK_HOLD; }
