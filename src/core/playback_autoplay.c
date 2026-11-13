/*
 * Episodes, Auto-play and the Next Episode prompt (ticket 14), part of the
 * Playback Controller; see playback.h. Rules (wayfinder 16):
 *
 *   - The next Episode is the regular Episode after the last one the file
 *     covers, by Season and number, never skipping a Missing one. Specials
 *     have none: nothing Auto-plays during or after one.
 *   - The prompt ("Next episode · S2·E6 · Title") comes at the first
 *     chapter titled like "Credits" / "End Credits" in the second half of
 *     the file (an "Opening Credits" never counts), with a 10 s countdown.
 *     With no such chapter it comes for the last credits_fallback of the
 *     file (15 s by default, not before half; ticket 48), and its
 *     countdown is the file's time left, so it ends with the file and
 *     nothing is cut: there Auto-play starts at the end of the file, never
 *     before. It shows only when the next Episode is in the same Season
 *     and plays, and "Still watching?" isn't due. OK plays now; Back
 *     dismisses it and the file ends to the page. Countdown end, OK, or
 *     the file ending plays the next Episode and marks the current one(s)
 *     Watched. The countdown holds while paused.
 *   - When the file ends with no Auto-play to do, an end screen
 *     (BS_PLAYBACK_END) shows instead: "End of Season 2" with "Play S3·E1"
 *     (no countdown); "S2·E6 missing"; "S2·E6 can't be played" (ticket 21);
 *     or "Still watching?" with "Play S2·E8" after still_watching_after
 *     consecutive Auto-plays with no input. With no playable next Season,
 *     unaired next Episodes, or the prompt dismissed, it returns straight
 *     to the page.
 *   - The overlay's Next Episode button plays the next playable Episode at
 *     once, across a Season too ("S3·E1"), keeping the current Resume Point
 *     and not marking it Watched.
 *   - auto_play = false: no prompt, no end screens; the button stays.
 *
 * Between Episodes the playback screen stays on the stack and the display
 * keeps its rate (chain.continuing skips bs_pb_switch_restore).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/playback_internal.h"
#include "core/tunables.h"
#include "core/util.h"

static bool running(const bs_playback *p)
{
    return p->active && (p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED);
}

static bool is_episode(const bs_playback *p) { return p->kind == BS_SUBJECT_EPISODE && p->series_key; }

/* ---- Lifecycle ------------------------------------------------------------------ */

static void clear_next(struct bs_pb_next *n)
{
    free(n->key);
    free(n->code);
    free(n->heading);
    *n = (struct bs_pb_next){0};
}

void bs_pb_autoplay_clear(bs_playback *p)
{
    free(p->series_key);
    p->series_key = NULL;
    bs_ptr_list_clear(&p->covered, free);
    clear_next(&p->next);
    free(p->end_title);
    p->end_title = NULL;
    p->end = BS_PLAYBACK_END_NONE;
}

static char *code_of(const bs_library_episode *e) { return bs_xasprintf("S%d·E%d", e->season, e->number); }

static char *heading_of(const bs_library_episode *e)
{
    if (e->title && *e->title)
        return bs_xasprintf("S%d·E%d · %s", e->season, e->number, e->title);
    return code_of(e);
}

/* Ticket 21's hook: an Episode already known to be Unplayable gets the
 * "can't be played" end screen instead of an Auto-play that would fail. */
static bool known_unplayable(bs_core *core, const char *key)
{
    return bs_library_unplayable(bs_core_library_db(core), BS_SUBJECT_EPISODE, key, NULL);
}

static int index_of(const bs_library_episodes *eps, const char *key)
{
    for (size_t i = 0; i < eps->count; i++)
        if (strcmp(eps->items[i].key, key) == 0)
            return (int)i;
    return -1;
}

/* The regular Episode after eps[last]. */
static void find_next(bs_core *core, bs_playback *p, const bs_library_episodes *eps, int last)
{
    clear_next(&p->next);
    if (p->season <= 0)
        return; /* nothing follows a special */
    for (size_t j = (size_t)last + 1; j < eps->count; j++) {
        const bs_library_episode *e = &eps->items[j];
        if (e->season <= 0)
            continue;
        bool new_season = e->season != p->season;
        int status = e->status == BS_EPISODE_PLAYABLE ? (known_unplayable(core, e->key) ? BS_PB_NEXT_UNPLAYABLE
                                                                                       : BS_PB_NEXT_PLAYABLE)
                     : e->status == BS_EPISODE_MISSING ? BS_PB_NEXT_MISSING
                                                       : BS_PB_NEXT_NONE; /* not aired yet: nothing to wait on */
        if (new_season && status != BS_PB_NEXT_PLAYABLE)
            status = BS_PB_NEXT_NONE; /* no playable next Season: straight back to the page */
        if (status == BS_PB_NEXT_NONE)
            return;
        p->next = (struct bs_pb_next){
            .status = status,
            .new_season = new_season,
            .key = bs_xstrdup(e->key),
            .code = code_of(e),
            .heading = heading_of(e),
        };
        return;
    }
}

bool bs_pb_autoplay_on_start(bs_core *core, bs_playback *p)
{
    sqlite3 *db = bs_core_library_db(core);
    p->series_key = bs_library_series_key_of(p->key);
    if (!p->series_key)
        return false;
    bs_library_episodes eps;
    if (!bs_library_series_episodes(db, p->series_key, bs_core_wall_ms(core), &eps))
        return false;
    int at = index_of(&eps, p->key);
    if (at < 0) {
        bs_library_episodes_clear(&eps);
        return false;
    }
    bs_library_episode_file_keys(db, p->key, &p->covered);
    int first = at, last = at;
    for (size_t i = 0; i < p->covered.count; i++) {
        int k = index_of(&eps, p->covered.items[i]);
        if (k >= 0 && k < first)
            first = k;
        if (k > last)
            last = k;
    }
    const bs_library_episode *a = &eps.items[first], *b = &eps.items[last];
    free(p->title);
    if (first == last)
        p->title = heading_of(a);
    else if (a->title && *a->title)
        p->title = bs_xasprintf("S%d·E%d–E%d · %s", a->season, a->number, b->number, a->title);
    else
        p->title = bs_xasprintf("S%d·E%d–E%d", a->season, a->number, b->number);
    p->season = b->season;
    find_next(core, p, &eps, last);
    bs_library_episodes_clear(&eps);
    return true;
}

/* ---- The prompt ----------------------------------------------------------------- */

static bool still_watching_due(const bs_core *core, const bs_playback *p)
{
    int after = bs_core_config(core)->playback.still_watching_after;
    return after > 0 && p->chain.autoplays >= after;
}

/* The next Episode follows in this Season and nothing stops it. */
static bool auto_play_on(const bs_core *core, const bs_playback *p)
{
    return bs_core_config(core)->playback.auto_play && is_episode(p) && p->season > 0;
}

/* "Credits", "End Credits", "Closing credits"; not "Opening Credits". */
static bool credits_title(const char *title)
{
    return title && bs_strcasestr(title, "credit") && !bs_strcasestr(title, "open");
}

/* When the prompt comes; -1 while the duration is unknown. Without a
 * credits chapter, credits_to_eof: the countdown runs to the file's end. */
static int64_t credits_at(const bs_core *core, bs_playback *p)
{
    if (p->credits_ms >= 0)
        return p->credits_ms;
    if (p->duration_ms <= 0)
        return -1;
    int64_t half = (int64_t)((double)p->duration_ms * BS_CREDITS_MIN_FRACTION);
    for (size_t i = 0; i < p->chapter_count; i++) {
        if (p->chapter_ms[i] >= half && credits_title(p->chapter_titles[i])) {
            p->credits_ms = p->chapter_ms[i];
            p->credits_to_eof = false;
            BS_LOG_D("playback", "credits chapter \"%s\" at %lld ms", p->chapter_titles[i],
                     (long long)p->credits_ms);
            return p->credits_ms;
        }
    }
    int64_t fallback = p->duration_ms - bs_core_config(core)->playback.credits_fallback_ms;
    p->credits_ms = fallback > half ? fallback : half;
    p->credits_to_eof = true;
    return p->credits_ms;
}

static bool prompt_wanted(bs_core *core, bs_playback *p)
{
    if (!running(p) || !auto_play_on(core, p) || p->prompt_dismissed)
        return false;
    if (p->next.status != BS_PB_NEXT_PLAYABLE || p->next.new_season || still_watching_due(core, p))
        return false;
    int64_t at = credits_at(core, p);
    return at >= 0 && p->position_ms >= at;
}

/* The countdown's next whole second after `now` (the model shows it). */
static void arm_step(bs_playback *p, int64_t now)
{
    int64_t left = p->countdown_due_ms - now;
    p->countdown_step_ms = left > 0 ? p->countdown_due_ms - (left - 1) / 1000 * 1000 : p->countdown_due_ms;
}

static int whole_s(int64_t ms) { return ms > 0 ? (int)((ms + 999) / 1000) : 0; }

/* Whole seconds left on the countdown: of the file without a credits
 * chapter (it holds with the picture), else of the 10 s. */
static int countdown_s(const bs_playback *p, int64_t now)
{
    if (p->credits_to_eof)
        return whole_s(p->duration_ms - p->position_ms);
    return whole_s(p->countdown_due_ms >= 0 ? p->countdown_due_ms - now : p->countdown_left_ms);
}

bool bs_pb_autoplay_on_position(bs_core *core, bs_playback *p)
{
    if (!is_episode(p))
        return false;
    bool want = prompt_wanted(core, p);
    if (want == p->prompt_up) {
        if (!want || !p->credits_to_eof)
            return false;
        /* The countdown runs with the file: a new second shows. */
        int left = countdown_s(p, 0);
        bool changed = left != p->countdown_shown_s;
        p->countdown_shown_s = left;
        return changed;
    }
    p->prompt_up = want;
    if (want && p->credits_to_eof) {
        /* No timer: the end of the file plays the next Episode. */
        p->countdown_due_ms = -1;
        p->countdown_shown_s = countdown_s(p, 0);
        p->countdown_left_ms = p->duration_ms - p->credits_ms;
        BS_LOG_I("playback", "Next Episode prompt: %s at the end of the file, in %d s", p->next.heading,
                 p->countdown_shown_s);
        return true;
    }
    p->countdown_left_ms = BS_AUTOPLAY_COUNTDOWN_MS;
    int64_t now = bs_pb_monotonic_now(core);
    p->countdown_due_ms = want && p->phase == BS_PLAYBACK_PLAYING ? now + p->countdown_left_ms : -1;
    if (p->countdown_due_ms >= 0)
        arm_step(p, now);
    if (want)
        BS_LOG_I("playback", "Next Episode prompt: %s in %d s", p->next.heading, BS_AUTOPLAY_COUNTDOWN_MS / 1000);
    return true;
}

void bs_pb_autoplay_paused_changed(bs_core *core, bs_playback *p)
{
    if (!p->prompt_up || p->credits_to_eof)
        return; /* without a credits chapter the countdown holds with the file */
    int64_t now = bs_pb_monotonic_now(core);
    if (p->phase == BS_PLAYBACK_PAUSED && p->countdown_due_ms >= 0) {
        p->countdown_left_ms = p->countdown_due_ms > now ? p->countdown_due_ms - now : 0;
        p->countdown_due_ms = -1;
    } else if (p->phase == BS_PLAYBACK_PLAYING && p->countdown_due_ms < 0) {
        p->countdown_due_ms = now + p->countdown_left_ms;
        arm_step(p, now);
    }
}

/* ---- Moving on -------------------------------------------------------------------- */

/* Ends this file and starts the next Episode in the same playback screen.
 * `autoplay` counts towards "Still watching?" (else the count starts
 * again); `finished` marks the file's Episodes Watched first. */
static void play_next(bs_core *core, bs_playback *p, bool autoplay, bool finished, const char *why)
{
    char *next = bs_xstrdup(p->next.key);
    if (finished) {
        p->finished = true; /* no Resume Point from the credits on (PB-5) */
        bs_pb_mark_watched(core, p, why);
    }
    int autoplays = autoplay ? p->chain.autoplays + 1 : 0;
    p->chain.continuing = true;
    bs_pb_finish(core, p, true, false, why);
    p->chain.continuing = false;
    p->chain.autoplays = autoplays;
    BS_LOG_I("playback", "%s: playing %s next%s", why, next, autoplay ? " (Auto-play)" : "");
    bs_pb_start(core, p, &(bs_subject){.kind = BS_SUBJECT_EPISODE, .key = next}, false);
    free(next);
}

/* The file ended into an end screen (takes `title`). The Player holds
 * nothing; the display keeps its rate in case Play follows. */
static void show_end(bs_core *core, bs_playback *p, bs_playback_end end, char *title)
{
    char *finished = bs_xstrdup(p->key);
    struct bs_pb_next next = p->next;
    p->next = (struct bs_pb_next){0};
    bs_pb_mark_watched(core, p, "end of file");
    p->chain.continuing = true;
    bs_pb_finish(core, p, true, false, "end of file");
    p->chain.continuing = false;
    p->active = true;
    p->phase = BS_PLAYBACK_END;
    p->kind = BS_SUBJECT_EPISODE;
    p->key = finished;
    p->series_key = bs_library_series_key_of(finished);
    p->next = next;
    p->end = end;
    p->end_title = title;
    bs_pb_still_from_now(core, p); /* 30 min with no input end it (PB-2) */
    bs_pb_switch_on_play(core, p); /* the Series' fanart, dimmed */
    BS_LOG_I("playback", "Auto-play stops: %s", title);
}

bool bs_pb_autoplay_on_eof(bs_core *core, bs_playback *p)
{
    if (!auto_play_on(core, p) || p->prompt_dismissed)
        return false;
    switch (p->next.status) {
    case BS_PB_NEXT_MISSING:
        show_end(core, p, BS_PLAYBACK_END_MISSING, bs_xasprintf("%s missing", p->next.code));
        return true;
    case BS_PB_NEXT_UNPLAYABLE:
        show_end(core, p, BS_PLAYBACK_END_UNPLAYABLE, bs_xasprintf("%s can't be played", p->next.code));
        return true;
    case BS_PB_NEXT_PLAYABLE:
        if (p->next.new_season)
            show_end(core, p, BS_PLAYBACK_END_SEASON, bs_xasprintf("End of Season %d", p->season));
        else if (still_watching_due(core, p))
            show_end(core, p, BS_PLAYBACK_END_STILL_WATCHING, bs_xstrdup("Still watching?"));
        else
            play_next(core, p, true, true, "end of file");
        return true;
    default:
        return false;
    }
}

int64_t bs_pb_autoplay_next_deadline_ms(const bs_playback *p)
{
    /* "Stop watching?" holds the countdown (ticket 68); it paused, too. */
    if (!running(p) || !p->prompt_up || p->countdown_due_ms < 0 || p->stop_asked)
        return -1;
    return bs_pb_min_deadline(p->countdown_step_ms, p->countdown_due_ms);
}

bool bs_pb_autoplay_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    if (!running(p) || !p->prompt_up || p->countdown_due_ms < 0 || p->stop_asked)
        return false;
    if (now_ms >= p->countdown_due_ms) {
        play_next(core, p, true, true, "Next Episode countdown");
        return true;
    }
    if (now_ms < p->countdown_step_ms)
        return false;
    arm_step(p, now_ms);
    return true;
}

/* ---- The Next Episode button --------------------------------------------------- */

const char *bs_pb_autoplay_button_label(const bs_playback *p)
{
    if (!is_episode(p) || p->season <= 0 || p->next.status != BS_PB_NEXT_PLAYABLE)
        return NULL;
    return p->next.new_season ? p->next.code : "Next Episode";
}

void bs_pb_autoplay_next_now(bs_core *core, bs_playback *p)
{
    if (bs_pb_autoplay_button_label(p))
        play_next(core, p, false, false, "Next Episode button");
}

/* ---- Input ------------------------------------------------------------------------- */

static bool end_has_play(const bs_playback *p)
{
    return (p->end == BS_PLAYBACK_END_SEASON || p->end == BS_PLAYBACK_END_STILL_WATCHING) && p->next.key;
}

bool bs_playback_autoplay_input(bs_core *core, bs_playback *p, const bs_action_event *event)
{
    if (!p->active)
        return false;
    bool end = p->phase == BS_PLAYBACK_END;
    if (event->phase != BS_ACTION_PRESS)
        return end;
    p->chain.autoplays = 0; /* someone is there */
    bs_action a = event->action;
    if (end) {
        bs_pb_still_from_now(core, p); /* someone is there: the 30 min start again (PB-2) */
        /* Said first: a finish clears the session, and its display restore
         * can be slow (ticket 66). */
        bs_playback_note(core, p, "the end screen");
        if ((a == BS_ACTION_SELECT || a == BS_ACTION_PLAY_PAUSE) && end_has_play(p)) {
            BS_LOG_I("playback", "end screen: playing %s", p->next.key);
            bs_pb_start(core, p, &(bs_subject){.kind = BS_SUBJECT_EPISODE, .key = p->next.key}, false);
        } else if (a == BS_ACTION_SELECT || a == BS_ACTION_PLAY_PAUSE || a == BS_ACTION_BACK || a == BS_ACTION_STOP) {
            bs_pb_finish(core, p, false, true, "end screen");
        }
        return true;
    }
    if (!p->prompt_up || !running(p) || p->ov_visible || p->dimmed)
        return false;
    if (a == BS_ACTION_SELECT) {
        bs_playback_note(core, p, "played the next Episode from the prompt");
        play_next(core, p, false, true, "Next Episode prompt");
        return true;
    }
    if (a == BS_ACTION_BACK) {
        p->input_note = "dismissed the Next Episode prompt";
        BS_LOG_I("playback", "Next Episode prompt dismissed");
        p->prompt_up = false;
        p->prompt_dismissed = true;
        p->countdown_due_ms = -1;
        return true;
    }
    return false;
}

/* ---- Screen Model ------------------------------------------------------------------ */

void bs_pb_autoplay_build_model(const bs_playback *p, bs_screen_model *model, bs_model_playback *out)
{
    if (!p->active)
        return;
    if (p->phase == BS_PLAYBACK_END) {
        out->end = p->end;
        bs_model_info_set_text(&out->end_title, p->end_title);
        if (!end_has_play(p))
            return;
        int section = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_EPISODE, p->next.key);
        bs_model_item_set_line(item, 0, "Play %s", p->next.code);
        item->primary = true;
        model->focus = (bs_focus){section, 0};
        return;
    }
    if (!running(p) || !p->prompt_up || !p->clock)
        return;
    out->prompt = true;
    out->prompt_label = bs_xasprintf("Next episode · %s", p->next.heading);
    out->countdown_s = countdown_s(p, p->clock->monotonic_ms(p->clock->self));
    out->countdown_total_s = whole_s(p->credits_to_eof ? p->countdown_left_ms : BS_AUTOPLAY_COUNTDOWN_MS);
}
