/*
 * The Playback Overlay, seeking and burn-in (ticket 12), part of the
 * Playback Controller; see bs_playback_on_input in playback.h for the
 * input rules. Everything here is a behavioural timer on the Clock port
 * (ADR 0010): the overlay hiding 4 s after the last input while playing,
 * the 400 ms hold threshold and the scrub steps, the mini progress bar,
 * the burn-in dim (5 min paused) and stop (30 min paused), and "Ends at"
 * moving on while paused. Each one is a deadline folded into
 * bs_playback_next_deadline_ms.
 *
 * Seeks are exact. A tap seeks when the key comes up (RELEASE), so a key
 * held past BS_REPEAT_DELAY_MS scrubs instead: the preview marker moves
 * on its own timer (BS_REPEAT_RATE_HZ steps a second) and the release
 * seeks once to it. Steps:
 *   normal (Left/Right, seek_forward/back): taps 10 s; held, 10 s steps
 *     growing to ~1% of the runtime over BS_SCRUB_RAMP_STEPS steps;
 *   fast (Shift held at the press, page_up/page_down = pad LB/RB,
 *     fast_forward/rewind): taps 60 s; held, ~5% of the runtime a step.
 * A seek's target stands for the position until mpv's time-pos catches
 * up, so quick taps add up (three taps = 30 s).
 */
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/playback_internal.h"
#include "core/screens/exit_confirm.h"
#include "core/store/state.h"
#include "core/tunables.h"
#include "core/util.h"

#define SCRUB_STEP_MS (1000 / BS_REPEAT_RATE_HZ)

/* The overlay's buttons, left to right. */
typedef enum button {
    BTN_PLAY_PAUSE,
    BTN_AUDIO,
    BTN_SUBTITLES,
    BTN_NEXT_EPISODE,
    BTN_HDR,  /* HDR output (ADR 0014): "HDR: On"/"HDR: Off", for an HDR file that could go out as HDR */
    BTN_INFO, /* the Info Panel (playback_info.c), last, when the Player can report stats */
    BTN_COUNT
} button;

static bool running(const bs_playback *p)
{
    return p->active && (p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED);
}

/* Ticket 14: Episodes with a next playable Episode get the Next Episode
 * button (playback_autoplay.c). */
static bool has_next_episode(const bs_playback *p) { return bs_pb_autoplay_button_label(p) != NULL; }

/* The buttons shown, left to right; returns how many. */
static int button_list(const bs_playback *p, button out[BTN_COUNT])
{
    int n = 0;
    out[n++] = BTN_PLAY_PAUSE;
    out[n++] = BTN_AUDIO;
    out[n++] = BTN_SUBTITLES;
    if (has_next_episode(p))
        out[n++] = BTN_NEXT_EPISODE;
    if (p->hdr_offer)
        out[n++] = BTN_HDR;
    if (p->info_offered)
        out[n++] = BTN_INFO;
    return n;
}

static int button_count(const bs_playback *p)
{
    button list[BTN_COUNT];
    return button_list(p, list);
}

/* HDR output (ADR 0014): the title's HDR on or off, at once, and
 * remembered for the Movie or the Series. */
static void toggle_hdr(bs_core *core, bs_playback *p)
{
    p->hdr_on = !p->hdr_on;
    const bs_player_port *player = bs_core_ports(core)->player;
    if (player && player->set_hdr_allowed)
        player->set_hdr_allowed(player->self, p->hdr_on);
    char *scope = bs_pb_scope_key(p);
    char *error = NULL;
    bool saved = bs_state_remember_hdr(bs_core_library_db(core), scope, !p->hdr_on, &error);
    if (!saved)
        BS_LOG_E("playback", "%s", error);
    BS_LOG_I("playback", "%s: HDR %s (%s)", scope, p->hdr_on ? "on" : "off", saved ? "remembered" : "this time only");
    free(error);
    free(scope);
}

/* ---- Lifecycle ----------------------------------------------------------------- */

void bs_pb_overlay_begin(bs_core *core, bs_playback *p)
{
    p->clock = bs_core_ports(core)->clock;
    p->ov_visible = false;
    p->ov_focus = -1;
    p->ov_hide_due_ms = -1;
    p->key_held = p->scrubbing = false;
    p->key_hold_due_ms = p->scrub_step_due_ms = -1;
    p->preview_ms = -1;
    p->seek_target_ms = -1;
    p->mini_until_ms = -1;
    p->dimmed = false;
    p->idle_since_ms = -1;
    p->ends_refresh_due_ms = -1;
    bs_pb_info_begin(core, p);
    /* p->shift survives: Shift may already be down. */
}

void bs_pb_overlay_free(bs_playback *p)
{
    for (size_t i = 0; i < p->chapter_count; i++)
        free(p->chapter_titles[i]);
    free(p->chapter_titles);
    free(p->chapter_ms);
    p->chapter_titles = NULL;
    p->chapter_ms = NULL;
    p->chapter_count = 0;
}

bool bs_pb_overlay_set_chapters(bs_playback *p, const bs_player_event *e)
{
    bs_pb_overlay_free(p);
    if (!e->chapter_count)
        return true;
    p->chapter_ms = bs_xcalloc(e->chapter_count, sizeof *p->chapter_ms);
    p->chapter_titles = bs_xcalloc(e->chapter_count, sizeof *p->chapter_titles);
    for (size_t i = 0; i < e->chapter_count; i++) {
        double s = e->chapters[i].start_s;
        p->chapter_ms[i] = bs_pb_ms_of_s(s);
        p->chapter_titles[i] = e->chapters[i].title ? bs_xstrdup(e->chapters[i].title) : NULL;
    }
    p->chapter_count = e->chapter_count;
    /* mpv lists them in file order; keep them ascending for the seeks. */
    for (size_t i = 1; i < p->chapter_count; i++) {
        for (size_t j = i; j > 0 && p->chapter_ms[j - 1] > p->chapter_ms[j]; j--) {
            int64_t t = p->chapter_ms[j];
            p->chapter_ms[j] = p->chapter_ms[j - 1];
            p->chapter_ms[j - 1] = t;
            char *title = p->chapter_titles[j];
            p->chapter_titles[j] = p->chapter_titles[j - 1];
            p->chapter_titles[j - 1] = title;
        }
    }
    BS_LOG_D("playback", "%zu chapters", p->chapter_count);
    return true;
}

/* ---- Positions --------------------------------------------------------------- */

/* time-pos this near a seek's target has caught up with it. */
#define SEEK_ARRIVED_MS 1500

static bool seek_arrived(const bs_playback *p)
{
    int64_t off = p->position_ms - p->seek_target_ms;
    return p->position_ms >= 0 && off > -SEEK_ARRIVED_MS && off < SEEK_ARRIVED_MS;
}

/* A seek mpv hasn't caught up with: until time-pos reaches the target (then
 * bs_pb_overlay_on_position ends it, so playback running on past the target
 * doesn't bring it back, Codex KP-7), or BS_SEEK_SETTLE_MS for one that
 * never arrives. */
static bool seek_settling(const bs_playback *p, int64_t now)
{
    if (p->seek_target_ms < 0 || now - p->seek_at_ms >= BS_SEEK_SETTLE_MS)
        return false;
    return !seek_arrived(p);
}

void bs_pb_overlay_on_position(bs_playback *p)
{
    if (p->seek_target_ms >= 0 && seek_arrived(p))
        p->seek_target_ms = -1;
}

/* Where playback is, counting a seek mpv hasn't caught up with yet. */
static int64_t current_ms(const bs_playback *p, int64_t now)
{
    if (seek_settling(p, now))
        return p->seek_target_ms;
    return p->position_ms > 0 ? p->position_ms : 0;
}

static int64_t clamp_position(const bs_playback *p, int64_t ms)
{
    if (p->duration_ms > 0) {
        int64_t last = p->duration_ms - BS_SEEK_END_MARGIN_MS;
        if (last < 0)
            last = 0;
        if (ms > last)
            ms = last;
    }
    return ms < 0 ? 0 : ms;
}

/* ---- Showing and hiding ------------------------------------------------------- */

/* "Ends at" changes each minute while paused: the next time it does. */
static void rearm_ends_refresh(bs_playback *p, int64_t now)
{
    p->ends_refresh_due_ms = -1;
    if (!p->ov_visible || p->phase != BS_PLAYBACK_PAUSED || p->duration_ms <= 0 || !p->clock)
        return;
    int64_t ends = p->clock->wall_ms(p->clock->self) + p->duration_ms - current_ms(p, now);
    int64_t into = ends % 60000;
    if (into < 0)
        into += 60000;
    p->ends_refresh_due_ms = now + (60000 - into);
}

static void rearm_hide(bs_playback *p, int64_t now)
{
    p->ov_hide_due_ms = p->ov_visible && !p->key_held ? now + BS_OVERLAY_HIDE_MS : -1;
}

static void show(bs_playback *p, int focus, int64_t now)
{
    p->ov_visible = true;
    p->ov_focus = focus;
    p->mini_until_ms = -1;
    rearm_hide(p, now);
    rearm_ends_refresh(p, now);
}

static void hide(bs_playback *p)
{
    p->ov_visible = false;
    p->ov_hide_due_ms = -1;
    p->ends_refresh_due_ms = -1;
}

void bs_pb_overlay_paused_changed(bs_core *core, bs_playback *p)
{
    int64_t now = bs_pb_monotonic_now(core);
    p->dimmed = false;
    if (p->phase == BS_PLAYBACK_PAUSED) {
        /* Paused: the overlay comes up (on the bar, unless it is up
         * already) and stays; burn-in counts from now. */
        if (!p->ov_visible)
            show(p, -1, now);
        p->ov_hide_due_ms = -1;
        p->idle_since_ms = now;
        rearm_ends_refresh(p, now);
    } else {
        /* Resumed: it goes (OK while paused resumes and hides it). */
        hide(p);
        p->idle_since_ms = -1;
    }
}

/* ---- Seeking ---------------------------------------------------------------- */

static void seek_to(bs_core *core, bs_playback *p, int64_t target, int64_t now, const char *why)
{
    target = clamp_position(p, target);
    const bs_player_port *player = bs_core_ports(core)->player;
    player->seek(player->self, (double)target / 1000.0, true);
    p->seek_target_ms = target;
    p->seek_at_ms = now;
    if (!p->ov_visible)
        p->mini_until_ms = now + BS_MINI_BAR_MS;
    rearm_ends_refresh(p, now);
    BS_LOG_D("playback", "%s: seek to %lld ms", why, (long long)target);
}

static int64_t scrub_step_ms(const bs_playback *p)
{
    if (p->hold_fast)
        return p->duration_ms > 0 ? (int64_t)((double)p->duration_ms * BS_SCRUB_FAST_FRACTION)
                                  : BS_SCRUB_FAST_UNKNOWN_MS;
    int64_t lo = BS_SEEK_STEP_MS;
    int64_t hi = p->duration_ms > 0 ? (int64_t)((double)p->duration_ms * BS_SCRUB_MAX_FRACTION) : lo;
    if (hi < lo)
        hi = lo;
    int k = p->scrub_steps < BS_SCRUB_RAMP_STEPS ? p->scrub_steps : BS_SCRUB_RAMP_STEPS;
    return lo + (hi - lo) * k / BS_SCRUB_RAMP_STEPS;
}

/* One step of the preview marker; the timer stops at either end. */
static void scrub_step(bs_playback *p, int64_t now)
{
    int64_t next = clamp_position(p, p->preview_ms + p->hold_dir * scrub_step_ms(p));
    p->scrub_steps++;
    bool moved = next != p->preview_ms;
    p->preview_ms = next;
    p->scrub_step_due_ms = moved ? now + SCRUB_STEP_MS : -1;
}

static void start_hold(bs_playback *p, bs_action action, int dir, bool fast, int64_t now)
{
    p->key_held = true;
    p->hold_action = action;
    p->hold_dir = dir;
    p->hold_fast = fast;
    p->key_hold_due_ms = now + BS_REPEAT_DELAY_MS;
    p->scrubbing = false;
    p->ov_hide_due_ms = -1; /* the overlay stays while a key is held */
}

static void end_hold(bs_playback *p, int64_t now)
{
    p->key_held = p->scrubbing = false;
    p->key_hold_due_ms = p->scrub_step_due_ms = -1;
    p->preview_ms = -1;
    rearm_hide(p, now);
}

/* The held key came up: a tap seeks one step, a scrub seeks to its marker. */
static void commit_hold(bs_core *core, bs_playback *p, int64_t now)
{
    if (p->scrubbing) {
        int64_t target = p->preview_ms;
        end_hold(p, now);
        seek_to(core, p, target, now, "scrub");
        return;
    }
    int64_t step = p->hold_fast ? BS_SEEK_BIG_STEP_MS : BS_SEEK_STEP_MS;
    int64_t target = current_ms(p, now) + p->hold_dir * step;
    end_hold(p, now);
    seek_to(core, p, target, now, "tap");
}

static void cancel_hold(bs_playback *p, int64_t now)
{
    BS_LOG_D("playback", "scrub cancelled");
    end_hold(p, now);
    if (!p->ov_visible)
        p->mini_until_ms = -1;
}

void bs_pb_overlay_drop_keys(bs_core *core, bs_playback *p)
{
    if (p->key_held)
        cancel_hold(p, bs_pb_monotonic_now(core));
    p->shift = false;
}

/* next_chapter / prev_chapter: to the next chapter's start; back to this
 * chapter's start, or the one before when just past it. */
static void chapter_seek(bs_core *core, bs_playback *p, int dir, int64_t now)
{
    if (!p->chapter_count)
        return;
    int64_t pos = current_ms(p, now);
    if (dir > 0) {
        for (size_t i = 0; i < p->chapter_count; i++) {
            if (p->chapter_ms[i] > pos + 500) {
                seek_to(core, p, p->chapter_ms[i], now, "next chapter");
                return;
            }
        }
        return; /* in the last one */
    }
    size_t cur = 0;
    bool found = false;
    for (size_t i = 0; i < p->chapter_count; i++) {
        if (p->chapter_ms[i] <= pos) {
            cur = i;
            found = true;
        }
    }
    if (!found) {
        seek_to(core, p, 0, now, "previous chapter");
        return;
    }
    if (pos - p->chapter_ms[cur] < BS_CHAPTER_BACK_GRACE_MS && cur > 0)
        cur--;
    seek_to(core, p, p->chapter_ms[cur], now, "previous chapter");
}

/* ---- "Stop watching?" (ticket 68) ------------------------------------------------ */

/* Back with nothing else to close, or stop: pause and ask. The overlay
 * shows beneath, as for any pause; the display stays as it is. */
static void ask_stop(bs_core *core, bs_playback *p, int64_t now)
{
    bs_playback_note(core, p, "asked \"Stop watching?\"");
    bool was_playing = p->phase == BS_PLAYBACK_PLAYING;
    if (!was_playing)
        BS_LOG_I("playback", "Stop watching? asked (already paused)"); /* else the pause's line says it */
    if (p->key_held)
        cancel_hold(p, now); /* the release would reach nobody (the core drops it for the dialog), so the hold must end here */
    p->shift = false;        /* likewise: no release will clear it */
    p->stop_resume = was_playing;
    if (p->stop_resume) {
        const bs_player_port *player = bs_core_ports(core)->player;
        player->set_pause(player->self, true);
        bs_pb_set_paused(core, p, true, "Stop watching? asked");
    }
    p->stop_asked = true;
    bs_core_push_screen(core, BS_SCREEN_exit_confirm, &(bs_confirm_params){.kind = BS_CONFIRM_STOP});
}

void bs_playback_answer_stop(bs_core *core, bs_playback *p, bool stop)
{
    bool resume = p->stop_resume;
    if (bs_core_screen_depth(core) && bs_core_top_kind(core) == BS_SCREEN_exit_confirm)
        bs_core_pop_screen(core); /* bs_playback_stop_closed */
    if (!p->active)
        return;
    if (stop) {
        bs_playback_note(core, p, "stopped (Stop watching?)");
        bs_playback_stop(core, p);
        return;
    }
    if (!resume || p->phase != BS_PLAYBACK_PAUSED)
        BS_LOG_I("playback", "Stop watching? Keep watching"); /* else the resume's line says it */
    if (p->phase != BS_PLAYBACK_PAUSED)
        return;
    if (resume) {
        bs_pb_toggle_pause_for(core, p, "Keep watching (Stop watching?)"); /* after a Display loss, the switch first (ticket 17) */
    } else {
        /* Someone is there: the burn-in counts from now. */
        p->dimmed = false;
        p->idle_since_ms = bs_pb_monotonic_now(core);
    }
}

void bs_playback_stop_closed(bs_playback *p) { p->stop_asked = p->stop_resume = false; }

/* ---- Input ------------------------------------------------------------------ */

/* A seek key's direction and speed; false for any other Action. */
static bool seek_key(const bs_playback *p, bs_action a, int *dir, bool *fast)
{
    switch (a) {
    case BS_ACTION_LEFT:
    case BS_ACTION_SEEK_BACK:
        *dir = -1;
        *fast = p->shift;
        return true;
    case BS_ACTION_RIGHT:
    case BS_ACTION_SEEK_FORWARD:
        *dir = 1;
        *fast = p->shift;
        return true;
    case BS_ACTION_PAGE_UP: /* pad LB */
    case BS_ACTION_REWIND:
        *dir = -1;
        *fast = true;
        return true;
    case BS_ACTION_PAGE_DOWN: /* pad RB */
    case BS_ACTION_FAST_FORWARD:
        *dir = 1;
        *fast = true;
        return true;
    default:
        return false;
    }
}

static void press_button(bs_core *core, bs_playback *p)
{
    button list[BTN_COUNT];
    int n = button_list(p, list);
    if (p->ov_focus < 0 || p->ov_focus >= n)
        return;
    switch (list[p->ov_focus]) {
    case BTN_PLAY_PAUSE:
        bs_playback_toggle_pause(core, p);
        break;
    case BTN_AUDIO:
        bs_playback_open_track_picker(core, p, BS_PICKER_AUDIO);
        break;
    case BTN_SUBTITLES:
        bs_playback_open_track_picker(core, p, BS_PICKER_SUBTITLES);
        break;
    case BTN_NEXT_EPISODE:
        bs_pb_autoplay_next_now(core, p); /* ticket 14 */
        break;
    case BTN_HDR:
        toggle_hdr(core, p);
        break;
    case BTN_INFO:
        bs_pb_info_toggle(core, p);
        break;
    case BTN_COUNT:
        break;
    }
}

static void on_press(bs_core *core, bs_playback *p, bs_action a, int64_t now)
{
    p->input_note = "acted";
    if (a == BS_ACTION_STOP) {
        ask_stop(core, p, now); /* ticket 68: asks, also over the dim or the overlay */
        return;
    }
    if (p->dimmed) {
        /* Burn-in: the first input only brings the picture back. */
        p->input_note = "woke the dimmed picture";
        p->dimmed = false;
        p->idle_since_ms = now;
        show(p, -1, now);
        return;
    }
    if (p->phase == BS_PLAYBACK_PAUSED)
        p->idle_since_ms = now;
    if (p->key_held) {
        if (p->scrubbing) {
            p->input_note = a == BS_ACTION_BACK ? "cancelled the scrub" : "nothing while scrubbing";
            if (a == BS_ACTION_BACK)
                cancel_hold(p, now);
            return; /* nothing else while scrubbing */
        }
        commit_hold(core, p, now); /* a tap that another key cut short */
    }
    if (p->ov_visible)
        rearm_hide(p, now);

    int dir;
    bool fast;
    bool on_buttons = p->ov_visible && p->ov_focus >= 0;
    if (seek_key(p, a, &dir, &fast) && !(on_buttons && (a == BS_ACTION_LEFT || a == BS_ACTION_RIGHT))) {
        start_hold(p, a, dir, fast, now);
        return;
    }
    switch (a) {
    case BS_ACTION_SELECT:
        if (on_buttons)
            press_button(core, p);
        else
            bs_playback_toggle_pause(core, p);
        break;
    case BS_ACTION_PLAY_PAUSE:
        bs_playback_toggle_pause(core, p);
        break;
    case BS_ACTION_BACK:
        /* Overlay shown: Back hides it (v1 issue 16), then the Info
         * Panel closes, else it asks "Stop watching?" (ticket 68). */
        if (p->ov_visible) {
            hide(p);
            p->input_note = "hid the Playback Overlay";
        } else if (p->info_open) {
            bs_pb_info_close(p);
            p->input_note = "closed the Info Panel";
        } else {
            ask_stop(core, p, now);
        }
        break;
    case BS_ACTION_LEFT: /* on the buttons; never wraps */
        if (p->ov_focus > 0)
            p->ov_focus--;
        break;
    case BS_ACTION_RIGHT:
        if (p->ov_focus < button_count(p) - 1)
            p->ov_focus++;
        break;
    case BS_ACTION_UP:
        if (!p->ov_visible)
            show(p, BTN_PLAY_PAUSE, now);
        else if (p->ov_focus >= 0)
            p->ov_focus = -1;
        break;
    case BS_ACTION_DOWN:
        if (!p->ov_visible)
            show(p, BTN_PLAY_PAUSE, now);
        else if (p->ov_focus < 0)
            p->ov_focus = BTN_PLAY_PAUSE;
        break;
    case BS_ACTION_MENU:
        bs_playback_open_track_picker(core, p, BS_PICKER_AUDIO | BS_PICKER_SUBTITLES);
        break;
    case BS_ACTION_NEXT_CHAPTER:
        chapter_seek(core, p, 1, now);
        break;
    case BS_ACTION_PREV_CHAPTER:
        chapter_seek(core, p, -1, now);
        break;
    default:
        break;
    }
}

void bs_playback_on_input(bs_core *core, bs_playback *p, const bs_action_event *event)
{
    if (!p->active || event->phase == BS_ACTION_REPEAT)
        return;
    bs_action a = event->action;
    bool press = event->phase == BS_ACTION_PRESS;
    if (a == BS_ACTION_FAST_MODIFIER) {
        p->shift = press;
        return;
    }
    if (!running(p)) {
        /* Starting, or a start-failure message. */
        if (!press)
            return;
        bool message = p->phase == BS_PLAYBACK_MESSAGE;
        if (message)
            bs_pb_still_from_now(core, p); /* someone is there: the 30 min start again (PB-2) */
        if (a == BS_ACTION_SELECT || a == BS_ACTION_PLAY_PAUSE) {
            /* A message: dismissing it ends the session. */
            bs_playback_note(core, p, message ? "dismissed the message" : "nothing while starting");
            bs_playback_toggle_pause(core, p);
        } else if (a == BS_ACTION_BACK || a == BS_ACTION_STOP) {
            bs_playback_note(core, p, message ? "dismissed the message" : "stopped (starting)");
            bs_playback_stop(core, p);
        } else {
            bs_playback_note(core, p, "nothing while starting");
        }
        return;
    }
    int64_t now = bs_pb_monotonic_now(core);
    if (press) {
        on_press(core, p, a, now);
    } else if (p->key_held && a == p->hold_action) {
        commit_hold(core, p, now);
    }
    if (running(p))
        rearm_ends_refresh(p, now);
}

/* ---- Time ------------------------------------------------------------------- */

int64_t bs_pb_overlay_next_deadline_ms(const bs_playback *p)
{
    if (!running(p))
        return -1;
    int64_t due = -1;
    if (p->key_held && !p->scrubbing)
        due = bs_pb_min_deadline(due, p->key_hold_due_ms);
    if (p->scrubbing)
        due = bs_pb_min_deadline(due, p->scrub_step_due_ms);
    if (p->ov_visible && p->phase == BS_PLAYBACK_PLAYING)
        due = bs_pb_min_deadline(due, p->ov_hide_due_ms);
    due = bs_pb_min_deadline(due, p->mini_until_ms);
    if (p->phase == BS_PLAYBACK_PAUSED && p->idle_since_ms >= 0)
        due = bs_pb_min_deadline(due, p->idle_since_ms + (p->dimmed ? BS_BURN_IN_STOP_MS : BS_BURN_IN_DIM_MS));
    due = bs_pb_min_deadline(due, p->ends_refresh_due_ms);
    return due;
}

bool bs_pb_overlay_tick(bs_core *core, bs_playback *p, int64_t now)
{
    if (!running(p))
        return false;
    bool changed = false;
    if (p->key_held && !p->scrubbing && p->key_hold_due_ms >= 0 && now >= p->key_hold_due_ms) {
        p->scrubbing = true;
        p->key_hold_due_ms = -1;
        p->scrub_steps = 0;
        p->preview_ms = current_ms(p, now);
        p->mini_until_ms = -1;
        scrub_step(p, now);
        changed = true;
    } else if (p->scrubbing && p->scrub_step_due_ms >= 0 && now >= p->scrub_step_due_ms) {
        scrub_step(p, now);
        changed = true;
    }
    if (p->ov_visible && p->phase == BS_PLAYBACK_PLAYING && p->ov_hide_due_ms >= 0 && now >= p->ov_hide_due_ms) {
        hide(p);
        changed = true;
    }
    if (p->mini_until_ms >= 0 && now >= p->mini_until_ms) {
        p->mini_until_ms = -1;
        changed = true;
    }
    if (p->phase == BS_PLAYBACK_PAUSED && p->idle_since_ms >= 0) {
        if (now >= p->idle_since_ms + BS_BURN_IN_STOP_MS) {
            /* Stop so the desktop's own idle rules take over. */
            bs_pb_finish(core, p, true, true, "paused 30 min");
            return true;
        }
        if (!p->dimmed && now >= p->idle_since_ms + BS_BURN_IN_DIM_MS) {
            BS_LOG_I("playback", "paused 5 min: dimming the picture");
            p->dimmed = true;
            hide(p);
            bs_pb_info_close(p);
            if (p->key_held)
                cancel_hold(p, now);
            changed = true;
        }
    }
    if (p->ends_refresh_due_ms >= 0 && now >= p->ends_refresh_due_ms) {
        rearm_ends_refresh(p, now);
        changed = true;
    }
    return changed;
}

/* ---- Screen Model ------------------------------------------------------------ */

void bs_pb_overlay_build_model(const bs_playback *p, bs_screen_model *model, bs_model_playback *out)
{
    if (!running(p) || !p->clock)
        return;
    int64_t now = p->clock->monotonic_ms(p->clock->self);
    if (seek_settling(p, now))
        out->position_ms = p->seek_target_ms / 1000 * 1000;
    out->overlay = p->ov_visible;
    out->bar_focused = p->ov_visible && p->ov_focus < 0;
    out->scrubbing = p->scrubbing;
    out->preview_ms = p->scrubbing ? p->preview_ms : -1;
    out->mini_bar = !p->ov_visible && !p->dimmed && (p->scrubbing || p->mini_until_ms >= 0);
    out->dimmed = p->dimmed;
    if (p->duration_ms > 0) {
        int64_t remaining = p->duration_ms - current_ms(p, now);
        out->ends_at_wall_ms = p->clock->wall_ms(p->clock->self) + (remaining > 0 ? remaining : 0);
    }
    if (p->chapter_count) {
        out->chapter_ms = bs_xcalloc(p->chapter_count, sizeof *out->chapter_ms);
        memcpy(out->chapter_ms, p->chapter_ms, p->chapter_count * sizeof *out->chapter_ms);
        out->chapter_count = p->chapter_count;
    }
    if (!p->ov_visible)
        return;
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    button list[BTN_COUNT];
    int n = button_list(p, list);
    for (int i = 0; i < n; i++) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        switch (list[i]) {
        case BTN_PLAY_PAUSE:
            bs_model_item_set_line(item, 0, "%s", p->phase == BS_PLAYBACK_PAUSED ? "Play" : "Pause");
            item->primary = true;
            break;
        case BTN_AUDIO:
            bs_model_item_set_line(item, 0, "Audio");
            break;
        case BTN_SUBTITLES:
            bs_model_item_set_line(item, 0, "Subtitles");
            break;
        case BTN_NEXT_EPISODE:
            bs_model_item_set_line(item, 0, "%s", bs_pb_autoplay_button_label(p)); /* or "S3·E1" (ticket 14) */
            break;
        case BTN_HDR:
            bs_model_item_set_line(item, 0, "%s", p->hdr_on ? "HDR: On" : "HDR: Off");
            break;
        case BTN_INFO:
            bs_model_item_set_line(item, 0, "Info");
            item->selected = p->info_open;
            break;
        case BTN_COUNT:
            break;
        }
    }
    model->focus = p->ov_focus >= 0 ? (bs_focus){section, p->ov_focus} : (bs_focus){-1, -1};
}

/* ---- The mouse (ticket 23) --------------------------------------------------- */

bool bs_playback_focus_button(bs_core *core, bs_playback *p, int which)
{
    if (!p->active || !running(p) || !p->ov_visible || p->scrubbing || which < 0 || which >= button_count(p))
        return false;
    p->ov_focus = which;
    rearm_hide(p, bs_pb_monotonic_now(core));
    return true;
}
