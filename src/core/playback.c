/* The Playback Controller; see playback.h. */
#include "core/playback.h"
#include "core/playback_internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/log.h"
#include "core/path_map.h"
#include "core/screens/screen.h"
#include "core/store/db.h"
#include "core/store/state.h"
#include "core/tunables.h"
#include "core/util.h"
#include "core/watch_rules.h"

bs_playback *bs_playback_new(void) { return bs_xcalloc(1, sizeof(bs_playback)); }

int64_t bs_pb_monotonic_now(const bs_core *core)
{
    const bs_clock_port *clock = bs_core_ports(core)->clock;
    return clock->monotonic_ms(clock->self);
}

static int64_t wall_now(const bs_core *core)
{
    const bs_clock_port *clock = bs_core_ports(core)->clock;
    return clock->wall_ms(clock->self);
}

static void clear_session(bs_playback *p)
{
    free(p->key);
    free(p->title);
    free(p->message);
    bs_pb_overlay_free(p);
    bs_pb_tracks_free(p);
    bs_pb_switch_clear(p);
    bs_pb_autoplay_clear(p);
    bs_pb_fail_clear(p);
    /* The display outlives the session (ticket 10), Auto-play's chain
     * runs from one Episode to the next (ticket 14), and start checks
     * still out are remembered (ticket 21). */
    struct bs_pb_display display = p->display;
    struct bs_pb_chain chain = p->chain;
    struct bs_pb_probes probes = p->probes;
    struct bs_pb_presenting presenting = p->presenting; /* UL-3 */
    *p = (bs_playback){0};
    p->display = display;
    p->chain = chain;
    p->probes = probes;
    p->presenting = presenting;
}

/* The keys Watch State is saved under: every Episode on the file (ticket
 * 14), or the Movie. */
static size_t watch_key_count(const bs_playback *p) { return p->covered.count ? p->covered.count : 1; }
static const char *watch_key(const bs_playback *p, size_t i)
{
    return p->covered.count ? (const char *)p->covered.items[i] : p->key;
}

/* An Episode getting a Resume Point or becoming Watched is its Series'
 * watch activity (wayfinder 04). */
static void touch_activity(bs_core *core, const bs_playback *p, int64_t now)
{
    if (!p->series_key)
        return;
    char *error = NULL;
    if (!bs_state_touch_series_activity(bs_core_library_db(core), p->series_key, now, &error)) {
        BS_LOG_E("playback", "%s", error);
        free(error);
    }
}

static void set_art_paused(bs_core *core, bs_playback *p, bool paused)
{
    const bs_artwork_port *art = bs_core_ports(core)->artwork;
    if (p->art_paused == paused)
        return;
    p->art_paused = paused;
    if (art && art->set_paused)
        art->set_paused(art->self, paused);
}

/* ---- Watch State ------------------------------------------------------------ */

static bool past_threshold(const bs_core *core, const bs_playback *p)
{
    return bs_watch_passed_threshold(p->position_ms, p->duration_ms, p->percent,
                                     bs_core_config(core)->watched_threshold);
}

/* Saves what playback measured, by the rules in watch_rules.h. Once
 * Watched, a Resume Point is saved again only while the position is back
 * below the threshold (a seek past it and back, PB-5); never for a file
 * that finished. */
void bs_pb_save(bs_core *core, bs_playback *p, const char *why)
{
    if (!p->played)
        return; /* nothing ran: Watch State stays as it was */
    int64_t resume = -1;
    bool keeps = bs_watch_keeps_resume_point(p->position_ms, p->duration_ms);
    if (keeps && !(p->watched && (p->finished || past_threshold(core, p))))
        resume = p->position_ms;
    char *error = NULL;
    int64_t now = wall_now(core);
    /* One commit per save, with the Series' activity: every Episode a
     * multi-episode file covers is saved, or none is (CD-2, X-2). */
    sqlite3 *db = bs_core_library_db(core);
    if (!bs_db_begin(db, &error)) {
        BS_LOG_E("playback", "state.db: saving the Resume Point of %s: %s", p->key, error);
        free(error);
        return;
    }
    for (size_t i = 0; i < watch_key_count(p); i++) {
        if (!bs_state_save_playback(db, watch_key(p, i), resume, p->duration_ms, now, &error)) {
            BS_LOG_E("playback", "%s", error);
            free(error);
            bs_db_rollback(db);
            return;
        }
    }
    if (resume > 0)
        touch_activity(core, p, now);
    if (!bs_db_commit(db, &error)) {
        BS_LOG_E("playback", "state.db: saving the Resume Point of %s: %s", p->key, error);
        free(error);
        bs_db_rollback(db);
        return;
    }
    if (resume > 0)
        BS_LOG_D("playback", "%s: Resume Point of %s saved at %lld ms", why, p->key, (long long)resume);
    else
        BS_LOG_D("playback", "%s: %s has no Resume Point (%s)", why, p->key,
                 keeps ? "Watched" : "too near the start");
}

static void check_threshold(bs_core *core, bs_playback *p)
{
    if (p->watched || !p->played || p->mark_failed)
        return;
    if (!past_threshold(core, p))
        return;
    char why[48];
    snprintf(why, sizeof why, "passed %g%%", bs_core_config(core)->watched_threshold);
    bs_pb_mark_watched(core, p, why);
}

void bs_pb_mark_watched(bs_core *core, bs_playback *p, const char *why)
{
    if (p->watched)
        return;
    char *error = NULL;
    int64_t now = wall_now(core);
    /* One commit with the Series' activity, as bs_pb_save: every Episode
     * the file covers is marked, or none is. A failure isn't tried again
     * on every time-pos, only after the next periodic save (PB-19). */
    sqlite3 *db = bs_core_library_db(core);
    if (!bs_db_begin(db, &error)) {
        BS_LOG_E("playback", "state.db: marking %s watched: %s", p->key, error);
        free(error);
        p->mark_failed = true;
        return;
    }
    for (size_t i = 0; i < watch_key_count(p); i++) {
        if (!bs_state_mark_watched(db, watch_key(p, i), true, now, &error)) {
            BS_LOG_E("playback", "%s", error);
            free(error);
            bs_db_rollback(db);
            p->mark_failed = true;
            return;
        }
    }
    touch_activity(core, p, now);
    if (!bs_db_commit(db, &error)) {
        BS_LOG_E("playback", "state.db: marking %s watched: %s", p->key, error);
        free(error);
        bs_db_rollback(db);
        p->mark_failed = true;
        return;
    }
    p->mark_failed = false;
    p->watched = true;
    BS_LOG_I("playback", "%s %s: marked Watched (%zu)", p->key, why, watch_key_count(p));
}

/* ---- Starting --------------------------------------------------------------- */

/* A start that failed before anything played: the message, until Back. */
void bs_pb_show_failure(bs_core *core, bs_playback *p, char *message)
{
    BS_LOG_W("playback", "%s: %s", p->key ? p->key : "?", message);
    free(p->message);
    p->message = message;
    p->phase = BS_PLAYBACK_MESSAGE;
    bs_pb_still_from_now(core, p);
    set_art_paused(core, p, false);
}

void bs_playback_play(bs_core *core, bs_playback *p, const bs_subject *subject, bool from_start)
{
    if (p->active) {
        BS_LOG_D("playback", "Play ignored: already playing %s", p->key);
        return;
    }
    if (!subject || (subject->kind != BS_SUBJECT_MOVIE && subject->kind != BS_SUBJECT_EPISODE) || !subject->key) {
        BS_LOG_W("playback", "Play: only Movies and Episodes play");
        return;
    }
    clear_session(p);
    p->chain = (struct bs_pb_chain){0}; /* a fresh start (ticket 14) */
    p->active = true;
    bs_core_push_screen(core, BS_SCREEN_playback, NULL);
    bs_pb_start(core, p, subject, from_start);
}

void bs_pb_start(bs_core *core, bs_playback *p, const bs_subject *subject, bool from_start)
{
    const bs_config *config = bs_core_config(core);
    char *key = bs_xstrdup(subject->key);
    clear_session(p);
    p->active = true;
    p->kind = subject->kind;
    p->key = key;
    p->position_ms = p->duration_ms = -1;
    p->percent = -1;
    p->save_due_ms = -1;
    p->credits_ms = p->countdown_due_ms = -1; /* ticket 14 */
    p->phase = BS_PLAYBACK_STARTING;
    p->from_start = from_start;
    p->started_ms = bs_pb_monotonic_now(core);

    char *source_path = NULL;
    bool episode = p->kind == BS_SUBJECT_EPISODE;
    if (episode) {
        /* Ticket 14: the Episode's file through Library Rules. */
        if (!bs_pb_autoplay_on_start(core, p) ||
            !bs_library_episode_file(bs_core_library_db(core), p->key, &source_path)) {
            bs_pb_show_failure(core, p, bs_xstrdup("This Episode has no file to play."));
            return;
        }
    } else if (!bs_library_movie_file(bs_core_library_db(core), p->key, &source_path, &p->title)) {
        bs_pb_show_failure(core, p, bs_xstrdup("This Movie has no file to play."));
        return;
    }
    bs_pb_switch_on_play(core, p);
    size_t rule = 0;
    char *path = bs_path_map(config->path_map, config->path_map_count, episode ? BS_SOURCE_SONARR : BS_SOURCE_RADARR,
                             source_path, &rule);
    if (!path) {
        bs_pb_show_failure(core, p, bs_xasprintf("No [[path_map]] rule covers %s. Run bigscreen paths to add one.",
                                           source_path));
        free(source_path);
        return;
    }
    free(source_path);
    /* The share is reachable and the file opens, asynchronously; then
     * bs_pb_load (ticket 21). */
    bs_pb_fail_check(core, p, path, config->path_map[rule].to);
}

void bs_pb_load(bs_core *core, bs_playback *p)
{
    const bs_ports *ports = bs_core_ports(core);
    const bs_config *config = bs_core_config(core);
    const char *path = p->path;
    bool from_start = p->from_start;
    bs_watch_state ws = bs_library_watch_state(bs_core_library_db(core), p->key);
    int64_t start_ms = bs_watch_start_ms(ws.resume_ms, from_start);
    const bs_player_port *player = ports->player;
    set_art_paused(core, p, true);
    /* The switch first, from the catalog's frame rate: the TV re-locks while
     * libmpv starts and opens the file. The start waits for whichever is
     * later, the first frame or Settle (playback_switch.c). */
    /* HDR output (ADR 0014): on unless the config or the title says off;
     * the catalog's dynamic range lets the early switch turn the Display's
     * HDR on too (ticket 03). */
    char *scope = bs_pb_scope_key(p);
    p->hdr_on = config->playback.hdr_output && !bs_state_hdr_off(bs_core_library_db(core), scope);
    free(scope);
    p->file_hdr = bs_library_file_hdr(bs_core_library_db(core), p->kind == BS_SUBJECT_EPISODE, p->key);
    bs_pb_switch_early(core, p,
                       bs_library_file_fps(bs_core_library_db(core), p->kind == BS_SUBJECT_EPISODE, p->key));
    p->load_id = bs_core_next_request_id(core); /* events about this file carry it back */
    int rc = player ? player->load(player->self, &(bs_player_load){.path = path,
                                                                   .start_s = (double)start_ms / 1000.0,
                                                                   .paused = true,
                                                                   .options = config->mpv,
                                                                   .option_count = config->mpv_count,
                                                                   .cache_mb = config->playback.cache_mb,
                                                                   .id = p->load_id,
                                                                   .hdr_allowed = p->hdr_on})
                    : -1;
    if (rc != 0) {
        bs_pb_switch_restore(core, p); /* an early switch, if any */
        p->early_fps = 0;
        bs_pb_show_failure(core, p, bs_xstrdup("bigscreen couldn't start its video player."));
        return;
    }
    p->player_loaded = true;
    char *shown = bs_core_shown_path(core, path);
    /* Ticket 51: say when the start is the Resume Point less the rewind. */
    char rewound[64] = "";
    if (start_ms != ws.resume_ms && !from_start && ws.resume_ms > 0)
        snprintf(rewound, sizeof rewound, " (Resume Point %lld ms, %d s back)", (long long)ws.resume_ms,
                 BS_RESUME_REWIND_MS / 1000);
    BS_LOG_I("playback", "%s %s from %lld ms%s: %s", from_start ? "play from start" : "play", p->key,
             (long long)start_ms, rewound, shown);
    free(shown);
}

/* ---- Running ------------------------------------------------------------------ */

void bs_pb_start_saving(bs_core *core, bs_playback *p) { p->save_due_ms = bs_pb_monotonic_now(core) + BS_PB_SAVE_INTERVAL_MS; }

void bs_pb_set_paused(bs_core *core, bs_playback *p, bool paused, const char *why)
{
    if (paused && p->phase == BS_PLAYBACK_PLAYING) {
        BS_LOG_I("playback", "paused %s: %s", p->key, why);
        p->phase = BS_PLAYBACK_PAUSED;
        p->save_due_ms = -1;
        bs_pb_save(core, p, "paused");
        bs_pb_switch_audio_playing(core, p, false); /* ticket 52 */
        bs_pb_overlay_paused_changed(core, p);
        bs_pb_autoplay_paused_changed(core, p);
    } else if (!paused && p->phase == BS_PLAYBACK_PAUSED) {
        BS_LOG_I("playback", "playing %s again: %s", p->key, why);
        p->phase = BS_PLAYBACK_PLAYING;
        bs_pb_switch_audio_playing(core, p, true); /* ticket 52 */
        bs_pb_start_saving(core, p);
        bs_pb_overlay_paused_changed(core, p);
        bs_pb_autoplay_paused_changed(core, p);
        bs_pb_fail_on_progress(core, p); /* the watchdog starts over (ticket 21) */
    }
}

void bs_pb_begin_playing(bs_core *core, bs_playback *p)
{
    p->phase = BS_PLAYBACK_PLAYING;
    bs_core_ports(core)->player->set_pause(bs_core_ports(core)->player->self, false);
    bs_pb_switch_audio_playing(core, p, true); /* ticket 52 */
    bs_pb_start_saving(core, p);
    bs_pb_overlay_begin(core, p);
    bs_pb_fail_on_progress(core, p); /* the watchdog (ticket 21) */
}

void bs_pb_close_overlays(bs_core *core)
{
    const bs_screen *content = bs_core_content_screen(core);
    if (bs_core_overlay_on_top(core) && content && content->kind == BS_SCREEN_playback)
        bs_core_pop_screen(core);
}

/* Ends the session: saves, stops the Player, releases the art, and pops the
 * playback screen unless it is already leaving. */
void bs_pb_finish(bs_core *core, bs_playback *p, bool stop_player, bool pop, const char *why)
{
    if (!p->active)
        return;
    if (p->phase != BS_PLAYBACK_MESSAGE)
        bs_pb_save(core, p, why);
    const bs_player_port *player = bs_core_ports(core)->player;
    if (stop_player && p->player_loaded && player)
        player->stop(player->self);
    /* The file is stopped (or ended) before the restore below is asked;
     * with BIGSCREEN_EXP_AUDIO_AFTER_HOLD the restore also waits for the
     * audio device to close (ticket 52). */
    bs_pb_switch_audio_playing(core, p, false);
    set_art_paused(core, p, false);
    p->chain.played |= p->played;
    bool changed = p->played;
    /* "ended" only for a file that played to its end; else it was closed
     * (by the user, at closing, after a failure). */
    BS_LOG_I("playback", "%s: %s %s", why, p->key, strcmp(why, "end of file") == 0 ? "ended" : "closed");
    /* The original display mode (ticket 10), unless the next Episode
     * follows at once (ticket 14): it finds the rate matching. */
    bool continuing = p->chain.continuing;
    if (!continuing) {
        bs_pb_switch_restore(core, p);
        changed |= p->chain.played; /* the page refreshes once Auto-play is over */
        p->chain = (struct bs_pb_chain){0};
    }
    clear_session(p);
    /* A picker (ticket 13) or "Stop watching?" (ticket 68) open when the
     * file ended, also when the next Episode or an end screen follows
     * (ticket 14). */
    if (pop || continuing)
        bs_pb_close_overlays(core);
    /* Notified before the pop: playback is still the content screen, so the
     * pages beneath only go stale, and the one beneath reloads once as the
     * pop shows it, with itself on top (tickets 14 and 45) and as a change
     * made while it was hidden (CS-1, ADR 0013). */
    if (changed)
        bs_core_data_changed(core, BS_CHANGE_WATCH);
    if (pop && bs_core_screen_depth(core) && bs_core_top_kind(core) == BS_SCREEN_playback)
        bs_core_pop_screen(core);
}

/* ---- An end screen or a message with nobody there (PB-2) ----------------------- */

/* The Notice a timed-out message leaves, keyed on the Movie or Episode. */
static char *failure_notice_key(const bs_playback *p) { return bs_xasprintf("playback:%s", p->key); }

static void clear_failure_notice(bs_core *core, const bs_playback *p)
{
    char *key = failure_notice_key(p);
    bs_core_notice_clear(core, key);
    free(key);
}

void bs_pb_still_from_now(bs_core *core, bs_playback *p) { p->still_since_ms = bs_pb_monotonic_now(core); }

static bool still_counts(const bs_playback *p)
{
    return p->active && (p->phase == BS_PLAYBACK_END || p->phase == BS_PLAYBACK_MESSAGE);
}

static int64_t still_deadline(const bs_playback *p)
{
    return still_counts(p) ? p->still_since_ms + BS_BURN_IN_STOP_MS : -1;
}

/* BS_BURN_IN_STOP_MS (as paused, ticket 12) with no input on an end
 * screen or a message: the session ends as Back would end it, so the
 * display goes back, the keep-awake holds drop and the page returns. A
 * message's sentence stays as a Notice, unless the Media Share's own
 * Notice already says it. */
static bool still_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    if (!still_counts(p) || now_ms < still_deadline(p))
        return false;
    if (p->phase == BS_PLAYBACK_MESSAGE && p->message) {
        const char *share = bs_core_notice_sentence(core, "media-share");
        if (!share || strcmp(share, p->message) != 0) {
            const char *title = p->title && *p->title ? p->title : "this";
            char *key = failure_notice_key(p);
            if (p->heading) /* mid-play: "Playback stopped" */
                bs_core_notice_raise(core, key, "Playback of %s stopped: %s", title, p->message);
            else
                bs_core_notice_raise(core, key, "Couldn't play %s: %s", title, p->message);
            free(key);
        }
    }
    BS_LOG_I("playback", "%s for %d min with no input: ending the session",
             p->phase == BS_PLAYBACK_END ? "an end screen" : "a message", BS_BURN_IN_STOP_MS / 60000);
    bs_pb_finish(core, p, true, true, p->phase == BS_PLAYBACK_END ? "end screen timed out" : "message timed out");
    return true;
}

/* ---- Player events ------------------------------------------------------------- */

int64_t bs_pb_ms_of_s(double s)
{
    if (!(s > 0))
        return 0; /* also NaN */
    if (s > BS_PB_MAX_PLAYER_S)
        s = BS_PB_MAX_PLAYER_S; /* also +Inf */
    return (int64_t)(s * 1000.0);
}

/* The Player's end of file, after the first frame and not a failure
 * (bs_pb_fail_on_end). Short of the end by the early-end rule, with
 * nothing logged, the stream stopped (PB-3): never Watched and no
 * Auto-play; the Resume Point is saved and the page comes back with no
 * message. Otherwise the file played to its end and is Watched whatever
 * the threshold saw (PB-6), then Auto-play or the page. */
static void on_eof(bs_core *core, bs_playback *p)
{
    if (bs_pb_fail_ended_early(p)) {
        BS_LOG_W("playback", "%s: end of file at %lld of %lld ms: not the end, the Resume Point stays", p->key,
                 (long long)p->position_ms, (long long)p->duration_ms);
        bs_pb_finish(core, p, false, true, "early end of file");
        return;
    }
    p->finished = true;
    bs_pb_mark_watched(core, p, "end of file");
    if (bs_pb_autoplay_on_eof(core, p))
        return; /* the next Episode, or an end screen (ticket 14) */
    bs_pb_finish(core, p, false, true, "end of file");
}

bool bs_playback_on_player_event(bs_core *core, bs_playback *p, const bs_player_event *e)
{
    if (e->kind == BS_PLAYER_AUDIO_RELEASED) /* also between sessions (ticket 52c) */
        return bs_pb_switch_on_audio_released(core, p, e->number > 0);
    if (e->load_id && e->load_id != p->load_id) {
        /* An earlier file's: its end must not close this session. */
        BS_LOG_D("playback", "Player event %d for load %llu dropped: the session is on %llu", (int)e->kind,
                 (unsigned long long)e->load_id, (unsigned long long)p->load_id);
        return false;
    }
    if (!p->active || p->phase == BS_PLAYBACK_MESSAGE || !p->player_loaded)
        return false;
    switch (e->kind) {
    case BS_PLAYER_LOADED:
        if (p->loaded)
            return false;
        p->loaded = true;
        p->hdr_offer = e->hdr_offer && bs_core_config(core)->playback.hdr_output;
        bs_pb_fail_on_loaded(core, p); /* it plays: the Unplayable mark goes (ticket 21) */
        clear_failure_notice(core, p); /* and a timed-out message's Notice (PB-2) */
        bs_pb_tracks_on_loaded(core, p); /* the tracks, before anything starts (ticket 13) */
        /* Switch the display and hold, or start now (ticket 10). */
        bs_pb_switch_on_loaded(core, p, e->fps);
        return true;
    case BS_PLAYER_TIME_POS: {
        int64_t old_s = p->position_ms / 1000, old_ms = p->position_ms;
        p->position_ms = bs_pb_ms_of_s(e->number);
        bs_pb_overlay_on_position(p); /* a seek it reached is over (Codex KP-7) */
        if (p->phase == BS_PLAYBACK_PLAYING)
            p->played = true;
        /* The hung-share watchdog sees it move (ticket 21). */
        bool waking = p->position_ms != old_ms && bs_pb_fail_on_progress(core, p);
        check_threshold(core, p);
        bool prompt = bs_pb_autoplay_on_position(core, p); /* the Next Episode prompt (ticket 14) */
        return prompt || waking || p->position_ms / 1000 != old_s;
    }
    case BS_PLAYER_DURATION:
        p->duration_ms = e->number > 0 ? bs_pb_ms_of_s(e->number) : -1;
        check_threshold(core, p);
        bs_pb_autoplay_on_position(core, p);
        return true;
    case BS_PLAYER_PERCENT_POS:
        p->percent = e->number;
        check_threshold(core, p);
        return false;
    case BS_PLAYER_PAUSE:
        /* mpv's own pause property; the echo of our own set_pause finds
         * the phase already changed and logs nothing. */
        bs_pb_set_paused(core, p, e->flag, e->flag ? "the Player paused" : "the Player played on");
        return true;
    case BS_PLAYER_CHAPTER_LIST: {
        bool changed = bs_pb_overlay_set_chapters(p, e);
        p->credits_ms = -1; /* found again from the new list (ticket 14) */
        return bs_pb_autoplay_on_position(core, p) || changed;
    }
    case BS_PLAYER_TRACK_LIST:
        return bs_pb_tracks_on_list(core, p, e);
    case BS_PLAYER_CACHE_STATE:
        bs_pb_fail_on_cache(p, e->flag);
        return false;
    case BS_PLAYER_STATS:
        return bs_pb_info_on_stats(p, e);
    case BS_PLAYER_END_FILE:
        /* Before the first frame it never started (Watch State stays as it
         * was); after it, an error or an early end with a read error
         * stops with a message (ticket 21). */
        if (bs_pb_fail_on_end(core, p, e))
            return true;
        p->player_loaded = false; /* the Player is done with it */
        if (e->end_reason == BS_PLAYER_END_EOF) {
            on_eof(core, p);
            return true;
        }
        bs_pb_finish(core, p, false, true,
               e->end_reason == BS_PLAYER_END_ERROR ? "playback failed" : "player stopped");
        return true;
    default:
        return false;
    }
}

int64_t bs_pb_min_deadline(int64_t a, int64_t b)
{
    if (a < 0)
        return b;
    if (b < 0)
        return a;
    return a < b ? a : b;
}

int64_t bs_playback_next_deadline_ms(const bs_playback *p)
{
    int64_t loss = bs_pb_loss_deadline(p); /* the Display's grace, also between sessions (ticket 17) */
    loss = bs_pb_min_deadline(loss, bs_pb_switch_restore_deadline(p)); /* also between sessions (ticket 52) */
    loss = bs_pb_min_deadline(loss, bs_pb_presenting_deadline(p));     /* not presenting, also between sessions (UL-3) */
    if (!p->active)
        return loss;
    int64_t due = p->phase == BS_PLAYBACK_PLAYING ? p->save_due_ms : -1;
    due = bs_pb_min_deadline(due, loss);
    /* Later tickets fold their own deadlines in here with bs_pb_min_deadline
     * (10: the hold; 12: overlay hide, scrub, burn-in). */
    due = bs_pb_min_deadline(due, bs_pb_switch_deadline(p));
    due = bs_pb_min_deadline(due, bs_pb_overlay_next_deadline_ms(p));
    due = bs_pb_min_deadline(due, bs_pb_info_deadline(p));
    due = bs_pb_min_deadline(due, bs_pb_autoplay_next_deadline_ms(p));
    due = bs_pb_min_deadline(due, bs_pb_fail_deadline(p)); /* the watchdog (ticket 21) */
    due = bs_pb_min_deadline(due, still_deadline(p));      /* an end screen or a message (PB-2) */
    return due;
}

bool bs_playback_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    bool changed = bs_pb_loss_tick(core, p, now_ms);  /* the Display's grace; may pause (ticket 17) */
    changed |= bs_pb_presenting_tick(core, p, now_ms); /* not presenting; may pause or start (UL-3) */
    changed |= bs_pb_switch_tick(core, p, now_ms);     /* the hold ending (ticket 10) */
    changed |= bs_pb_overlay_tick(core, p, now_ms);    /* may end the session (ticket 12) */
    changed |= bs_pb_info_tick(core, p, now_ms);       /* the Info Panel's next ask */
    changed |= bs_pb_autoplay_tick(core, p, now_ms);   /* the countdown; may start the next Episode (ticket 14) */
    changed |= bs_pb_fail_tick(core, p, now_ms);       /* the watchdog; may stop (ticket 21) */
    changed |= still_tick(core, p, now_ms);            /* may end the session (PB-2) */
    if (!p->active || p->phase != BS_PLAYBACK_PLAYING || p->save_due_ms < 0 || now_ms < p->save_due_ms)
        return changed;
    p->mark_failed = false; /* the threshold may try the mark again (PB-19) */
    bs_pb_save(core, p, "periodic");
    p->save_due_ms = now_ms + BS_PB_SAVE_INTERVAL_MS;
    return changed;
}

/* ---- The playback screen ------------------------------------------------------ */

bool bs_playback_active(const bs_playback *p) { return p->active; }

bool bs_playback_holds_sync(const bs_playback *p)
{
    return p->active && (p->phase == BS_PLAYBACK_STARTING || p->phase == BS_PLAYBACK_HOLD ||
                         p->phase == BS_PLAYBACK_PLAYING);
}

static bool rebind_key(sqlite3 *db, char **key)
{
    char *now = *key ? bs_library_episode_key_now(db, *key) : NULL;
    if (!now)
        return false;
    BS_LOG_I("playback", "%s is now %s", *key, now);
    free(*key);
    *key = now;
    return true;
}

void bs_playback_on_titles_changed(bs_core *core, bs_playback *p)
{
    if (!p->active || p->kind != BS_SUBJECT_EPISODE)
        return;
    sqlite3 *db = bs_core_library_db(core);
    rebind_key(db, &p->key);
    for (size_t i = 0; i < p->covered.count; i++)
        rebind_key(db, (char **)&p->covered.items[i]);
    rebind_key(db, &p->next.key);
}

void bs_playback_note(bs_core *core, bs_playback *p, const char *what)
{
    p->input_note = what;
    bs_core_first_key_now(core);
}

static const char *phase_name(const bs_playback *p)
{
    switch (p->phase) {
    case BS_PLAYBACK_STARTING:
        return "starting";
    case BS_PLAYBACK_HOLD:
        return "in the hold";
    case BS_PLAYBACK_PLAYING:
        return "playing";
    case BS_PLAYBACK_PAUSED:
        return p->dimmed ? "paused, dimmed" : "paused";
    case BS_PLAYBACK_MESSAGE:
        return "a message";
    case BS_PLAYBACK_END:
        return "an end screen";
    default:
        return "off";
    }
}

bool bs_playback_first_key(bs_core *core, bs_playback *p, char *state, size_t size)
{
    if (!p->active || p->first_key_seen)
        return false;
    p->first_key_seen = true;
    p->input_note = NULL;
    snprintf(state, size, "%s, overlay %s%s, %lld ms after Play", phase_name(p), p->ov_visible ? "shown" : "hidden",
             p->prompt_up ? ", Next Episode prompt up" : "", (long long)(bs_pb_monotonic_now(core) - p->started_ms));
    return true;
}

void bs_playback_first_key_again(bs_playback *p) { p->first_key_seen = false; }

const char *bs_playback_input_note(const bs_playback *p) { return p->input_note; }

void bs_playback_toggle_pause(bs_core *core, bs_playback *p)
{
    bs_pb_toggle_pause_for(core, p, "the Household pressed Play/Pause");
}

void bs_pb_toggle_pause_for(bs_core *core, bs_playback *p, const char *why)
{
    if (!p->active)
        return;
    if (p->phase == BS_PLAYBACK_MESSAGE) {
        bs_pb_finish(core, p, false, true, "message dismissed");
        return;
    }
    if (p->phase != BS_PLAYBACK_PLAYING && p->phase != BS_PLAYBACK_PAUSED)
        return; /* still starting */
    bool pause = p->phase == BS_PLAYBACK_PLAYING;
    if (!pause && bs_pb_loss_resume(core, p))
        return; /* after a Display loss: the play-start switch first (ticket 17) */
    const bs_player_port *player = bs_core_ports(core)->player;
    player->set_pause(player->self, pause);
    bs_pb_set_paused(core, p, pause, why);
}

void bs_playback_stop(bs_core *core, bs_playback *p)
{
    bs_pb_finish(core, p, true, true, p->phase == BS_PLAYBACK_MESSAGE ? "message dismissed" : "stopped by the user");
}

void bs_playback_abandon(bs_core *core, bs_playback *p) { bs_pb_finish(core, p, true, false, "closing"); }

void bs_playback_close(bs_core *core, bs_playback *p)
{
    /* Not through the input: the picker on top would take the stop. */
    bs_pb_finish(core, p, true, true, "closing");
    bs_pb_switch_restore_now(core, p); /* no waiting for the audio device (ticket 52) */
}

void bs_playback_free(bs_core *core, bs_playback *p)
{
    if (!p)
        return;
    bs_playback_abandon(core, p);
    bs_pb_switch_restore_now(core, p); /* the core is closing: no waiting for the audio device (ticket 52) */
    clear_session(p);
    bs_pb_fail_free_probes(p);
    free(p);
}

void bs_playback_build_model(const bs_playback *p, bs_screen_model *model)
{
    if (!p->active)
        return;
    bs_model_playback *out = bs_model_set_playback(model, p->phase, p->kind ? p->kind : BS_SUBJECT_MOVIE, p->key,
                                                   p->title);
    out->video = p->phase != BS_PLAYBACK_MESSAGE && p->phase != BS_PLAYBACK_END;
    out->position_ms = p->position_ms >= 0 ? p->position_ms / 1000 * 1000 : -1;
    out->duration_ms = p->duration_ms;
    bs_model_info_set_text(&out->message, p->message);
    bs_pb_switch_build_model(p, model); /* the hold screen's art (ticket 10) */
    bs_pb_overlay_build_model(p, model, out);
    bs_pb_info_build_model(p, out);
    bs_pb_autoplay_build_model(p, model, out); /* the prompt and the end screens (ticket 14) */
    bs_pb_fail_build_model(p, out);            /* the heading, detail and waiting (ticket 21) */
}
