#include "core/store/state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/store/db.h"
#include "core/util.h"

/* What state.db knows about one Movie or Episode; -1 stands for NULL. */
typedef struct arrival_row {
    bool known;
    bool has_file;
    int64_t arrival_ms;
    int64_t last_seen_without_file_ms;
} arrival_row;

static int64_t column_or(sqlite3_stmt *st, int col, int64_t fallback)
{
    return sqlite3_column_type(st, col) == SQLITE_NULL ? fallback : sqlite3_column_int64(st, col);
}

/* The Arrival rules, as a pure step from the previous row to the next.
 * `date_added_ms` is the file's dateAdded (-1 = unknown). */
static arrival_row after_sighting(arrival_row prev, bool has_file, int64_t date_added_ms, int64_t now_ms)
{
    arrival_row next = prev.known ? prev : (arrival_row){.arrival_ms = -1, .last_seen_without_file_ms = -1};
    next.known = true;
    if (!has_file) {
        next.has_file = false;
        next.last_seen_without_file_ms = now_ms;
        return next;
    }
    next.has_file = true;
    if (prev.known && prev.has_file && prev.arrival_ms >= 0)
        return next; /* an upgrade, or nothing new: Arrival stays */
    int64_t added = date_added_ms >= 0 ? date_added_ms : now_ms;
    if (prev.known && prev.last_seen_without_file_ms > added)
        added = prev.last_seen_without_file_ms;
    next.arrival_ms = added;
    return next;
}

static void bind_or_null(sqlite3_stmt *st, int index, int64_t value)
{
    if (value >= 0)
        sqlite3_bind_int64(st, index, value);
    else
        sqlite3_bind_null(st, index);
}

/* The two statements that read and write one arrival table. */
typedef struct arrival_table {
    sqlite3_stmt *get, *put;
} arrival_table;

static bool arrival_open(sqlite3 *db, const char *table, arrival_table *t)
{
    *t = (arrival_table){0};
    char *get = bs_xasprintf("SELECT has_file, arrival_ms, last_seen_without_file_ms FROM %s WHERE key = ?1", table);
    char *put = bs_xasprintf("INSERT OR REPLACE INTO %s (key, has_file, arrival_ms, last_seen_without_file_ms)"
                             " VALUES (?1, ?2, ?3, ?4)",
                             table);
    bool ok = sqlite3_prepare_v2(db, get, -1, &t->get, NULL) == SQLITE_OK &&
              sqlite3_prepare_v2(db, put, -1, &t->put, NULL) == SQLITE_OK;
    free(get);
    free(put);
    return ok;
}

static void arrival_close(arrival_table *t)
{
    sqlite3_finalize(t->get);
    sqlite3_finalize(t->put);
}

static bool arrival_record(arrival_table *t, const char *key, bool has_file, int64_t date_added_ms, int64_t now_ms)
{
    arrival_row prev = {0};
    bs_db_bind_text(t->get, 1, key);
    int rc = sqlite3_step(t->get);
    if (rc == SQLITE_ROW)
        prev = (arrival_row){
            .known = true,
            .has_file = sqlite3_column_int(t->get, 0) != 0,
            .arrival_ms = column_or(t->get, 1, -1),
            .last_seen_without_file_ms = column_or(t->get, 2, -1),
        };
    sqlite3_reset(t->get);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE)
        return false;
    arrival_row next = after_sighting(prev, has_file, date_added_ms, now_ms);
    /* A Title that has a file and has not changed is not written again. */
    if (prev.known && next.has_file == prev.has_file && next.arrival_ms == prev.arrival_ms &&
        next.last_seen_without_file_ms == prev.last_seen_without_file_ms)
        return true;
    bs_db_bind_text(t->put, 1, key);
    sqlite3_bind_int(t->put, 2, next.has_file);
    bind_or_null(t->put, 3, next.arrival_ms);
    bind_or_null(t->put, 4, next.last_seen_without_file_ms);
    bool ok = sqlite3_step(t->put) == SQLITE_DONE;
    sqlite3_reset(t->put);
    return ok;
}

bool bs_state_record_movie_sightings(sqlite3 *db, const bs_movie_list *movies, int64_t now_ms, char **error)
{
    *error = NULL;
    arrival_table t;
    bool ok = arrival_open(db, "movie_arrival", &t);
    for (size_t i = 0; ok && i < movies->count; i++) {
        const bs_movie *m = &movies->items[i];
        ok = arrival_record(&t, m->key, m->has_file, m->file_date_added_ms, now_ms);
    }
    if (!ok)
        *error = bs_xasprintf("state.db: recording Arrival: %s", sqlite3_errmsg(db));
    arrival_close(&t);
    return ok;
}

/* What an Episode's fallback key hands over to its tvdb key, in order
 * (?1 the tvdb key, ?2 the fallback key). Ticket 13's track choices are per
 * Series, so they never need it.
 *
 * Watch State: when the tvdb key already has a row (a session that saved
 * under the old key while the move happened, Codex KD-02), the two merge
 * into it: Watched wins, with the earlier time it became Watched; the more
 * recently played row gives the Resume Point, duration and last played
 * time. The old row then goes, and a lone old row just moves.
 *
 * Arrival: if the tvdb key already has a row, it wins and the old row
 * stays where it is. */
#define OLD_IS_NEWER "coalesce(o.last_played_ms, -1) > coalesce(n.last_played_ms, -1)"
static const char *const episode_key_moves[] = {
    "UPDATE watch_state AS n SET"
    " watched = max(n.watched, o.watched),"
    " watched_at_ms = CASE WHEN n.watched AND o.watched"
    "   THEN coalesce(min(n.watched_at_ms, o.watched_at_ms), n.watched_at_ms, o.watched_at_ms)"
    "   WHEN n.watched THEN n.watched_at_ms WHEN o.watched THEN o.watched_at_ms END,"
    " resume_ms = CASE WHEN " OLD_IS_NEWER " THEN o.resume_ms ELSE n.resume_ms END,"
    " duration_ms = CASE WHEN " OLD_IS_NEWER " THEN coalesce(o.duration_ms, n.duration_ms)"
    "   ELSE coalesce(n.duration_ms, o.duration_ms) END,"
    " last_played_ms = CASE WHEN " OLD_IS_NEWER " THEN o.last_played_ms ELSE n.last_played_ms END"
    " FROM watch_state AS o WHERE n.key = ?1 AND o.key = ?2",
    "DELETE FROM watch_state WHERE key = ?2 AND EXISTS (SELECT 1 FROM watch_state WHERE key = ?1)",
    "UPDATE watch_state SET key = ?1 WHERE key = ?2",
    "UPDATE OR IGNORE episode_arrival SET key = ?1 WHERE key = ?2",
};
#undef OLD_IS_NEWER

bool bs_state_record_episode_sightings(sqlite3 *db, const bs_episode_list *episodes, int64_t now_ms, bool *watch_moved,
                                       char **error)
{
    *error = NULL;
    enum { MOVES = sizeof episode_key_moves / sizeof episode_key_moves[0] };
    sqlite3_stmt *move[MOVES] = {0};
    bool ok = true;
    for (size_t k = 0; ok && k < MOVES; k++)
        ok = sqlite3_prepare_v2(db, episode_key_moves[k], -1, &move[k], NULL) == SQLITE_OK;
    for (size_t i = 0; ok && i < episodes->count; i++) {
        const bs_episode *e = &episodes->items[i];
        if (strcmp(e->key, e->fallback_key) == 0)
            continue;
        for (size_t k = 0; ok && k < MOVES; k++) {
            bs_db_bind_text(move[k], 1, e->key);
            bs_db_bind_text(move[k], 2, e->fallback_key);
            ok = sqlite3_step(move[k]) == SQLITE_DONE;
            /* The first three are Watch State's (Codex R3C-2). */
            if (ok && k < 3 && sqlite3_changes(db) > 0)
                *watch_moved = true;
            sqlite3_reset(move[k]);
        }
    }
    for (size_t k = 0; k < MOVES; k++)
        sqlite3_finalize(move[k]);
    arrival_table t = {0};
    ok = ok && arrival_open(db, "episode_arrival", &t);
    for (size_t i = 0; ok && i < episodes->count; i++) {
        const bs_episode *e = &episodes->items[i];
        const bs_episode_file *f = bs_episode_list_file(episodes, e->file_id);
        ok = arrival_record(&t, e->key, f != NULL, f ? f->date_added_ms : -1, now_ms);
    }
    arrival_close(&t);
    if (!ok)
        *error = bs_xasprintf("state.db: recording Episode Arrival: %s", sqlite3_errmsg(db));
    return ok;
}

bool bs_state_mark_watched(sqlite3 *db, const char *key, bool watched, int64_t now_ms, char **error)
{
    *error = NULL;
    sqlite3_stmt *st = NULL;
    const char *sql = watched ? "INSERT INTO watch_state (key, watched, watched_at_ms) VALUES (?1, 1, ?2)"
                                " ON CONFLICT (key) DO UPDATE SET resume_ms = NULL,"
                                " watched_at_ms = CASE WHEN watched = 1 THEN coalesce(watched_at_ms, ?2) ELSE ?2 END,"
                                " watched = 1"
                              : "UPDATE watch_state SET watched = 0, resume_ms = NULL, watched_at_ms = NULL"
                                " WHERE key = ?1";
    bool ok = sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, key);
        if (watched)
            sqlite3_bind_int64(st, 2, now_ms);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    if (!ok)
        *error = bs_xasprintf("state.db: marking %s %s: %s", key, watched ? "watched" : "unwatched", sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return ok;
}

bool bs_state_save_playback(sqlite3 *db, const char *key, int64_t resume_ms, int64_t duration_ms, int64_t now_ms,
                            char **error)
{
    *error = NULL;
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(db,
                                 "INSERT INTO watch_state (key, resume_ms, duration_ms, last_played_ms)"
                                 " VALUES (?1, ?2, ?3, ?4)"
                                 " ON CONFLICT (key) DO UPDATE SET resume_ms = ?2,"
                                 " duration_ms = coalesce(?3, duration_ms), last_played_ms = ?4",
                                 -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, key);
        bind_or_null(st, 2, resume_ms > 0 ? resume_ms : -1);
        bind_or_null(st, 3, duration_ms > 0 ? duration_ms : -1);
        sqlite3_bind_int64(st, 4, now_ms);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    if (!ok)
        *error = bs_xasprintf("state.db: saving the Resume Point of %s: %s", key, sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return ok;
}

bool bs_state_touch_series_activity(sqlite3 *db, const char *series_key, int64_t now_ms, char **error)
{
    *error = NULL;
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(db,
                                 "INSERT INTO series_state (key, last_activity_ms) VALUES (?1, ?2)"
                                 " ON CONFLICT (key) DO UPDATE SET last_activity_ms = excluded.last_activity_ms",
                                 -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, series_key);
        sqlite3_bind_int64(st, 2, now_ms);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    if (!ok)
        *error = bs_xasprintf("state.db: recording watch activity on %s: %s", series_key, sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return ok;
}

bool bs_state_set_follow(sqlite3 *db, const char *series_key, bs_follow_state follow, char **error)
{
    *error = NULL;
    const char *name = follow == BS_FOLLOW_FOLLOWING ? "following" : follow == BS_FOLLOW_IGNORED ? "ignored" : "automatic";
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(db,
                                 "INSERT INTO series_state (key, follow_state) VALUES (?1, ?2)"
                                 " ON CONFLICT (key) DO UPDATE SET follow_state = excluded.follow_state",
                                 -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, series_key);
        bs_db_bind_text(st, 2, name);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    if (!ok)
        *error = bs_xasprintf("state.db: setting the Follow State of %s: %s", series_key, sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return ok;
}

bool bs_state_clear_series_activity(sqlite3 *db, const char *series_key, char **error)
{
    *error = NULL;
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(db, "UPDATE series_state SET last_activity_ms = NULL WHERE key = ?1", -1, &st,
                                 NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, series_key);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    if (!ok)
        *error = bs_xasprintf("state.db: clearing the watch activity of %s: %s", series_key, sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return ok;
}

bool bs_state_save_grid_prefs(sqlite3 *db, const char *grid, bs_grid_prefs prefs, char **error)
{
    *error = NULL;
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(db,
                                 "INSERT INTO grid_prefs (grid, sort, unwatched_only) VALUES (?1, ?2, ?3)"
                                 " ON CONFLICT (grid) DO UPDATE SET sort = ?2, unwatched_only = ?3",
                                 -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, grid);
        bs_db_bind_text(st, 2, bs_grid_sort_id(prefs.sort));
        sqlite3_bind_int(st, 3, prefs.unwatched_only);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    if (!ok)
        *error = bs_xasprintf("state.db: saving the %s grid's sort and filter: %s", grid, sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return ok;
}

/* ---- Remembered track choices (ticket 13) ------------------------------------- */

bool bs_state_track_memory(sqlite3 *db, const char *key, bs_track_memory *out)
{
    *out = (bs_track_memory){0};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT audio_lang, sub_lang, sub_kind FROM track_choice WHERE key = ?1", -1, &st,
                           NULL) != SQLITE_OK)
        return false;
    bs_db_bind_text(st, 1, key);
    bool found = sqlite3_step(st) == SQLITE_ROW;
    if (found) {
        const char *audio = (const char *)sqlite3_column_text(st, 0);
        const char *lang = (const char *)sqlite3_column_text(st, 1);
        const char *kind = (const char *)sqlite3_column_text(st, 2);
        if (audio) {
            out->has_audio = true;
            snprintf(out->audio_lang, sizeof out->audio_lang, "%s", audio);
        }
        if (kind && bs_track_kind_parse(kind, &out->sub_kind)) {
            out->has_subtitles = true;
            snprintf(out->sub_lang, sizeof out->sub_lang, "%s", lang ? lang : "");
        }
        found = out->has_audio || out->has_subtitles;
    }
    sqlite3_finalize(st);
    return found;
}

bool bs_state_remember_audio(sqlite3 *db, const char *key, const char *lang, char **error)
{
    sqlite3_stmt *st;
    bool ok = sqlite3_prepare_v2(db,
                                 "INSERT INTO track_choice (key, audio_lang) VALUES (?1, ?2) "
                                 "ON CONFLICT(key) DO UPDATE SET audio_lang = excluded.audio_lang",
                                 -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, key);
        bs_db_bind_text(st, 2, lang);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    if (!ok)
        *error = bs_xasprintf("state.db: remembering the audio of %s: %s", key, sqlite3_errmsg(db));
    return ok;
}

bool bs_state_remember_subtitles(sqlite3 *db, const char *key, const char *lang, bs_track_kind kind, char **error)
{
    sqlite3_stmt *st;
    bool ok = sqlite3_prepare_v2(db,
                                 "INSERT INTO track_choice (key, sub_lang, sub_kind) VALUES (?1, ?2, ?3) "
                                 "ON CONFLICT(key) DO UPDATE SET sub_lang = excluded.sub_lang, "
                                 "sub_kind = excluded.sub_kind",
                                 -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, key);
        bs_db_bind_text(st, 2, lang);
        bs_db_bind_text(st, 3, bs_track_kind_name(kind));
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    if (!ok)
        *error = bs_xasprintf("state.db: remembering the subtitles of %s: %s", key, sqlite3_errmsg(db));
    return ok;
}

static bool forget(sqlite3 *db, const char *key, const char *set_sql, const char *what, char **error)
{
    bool ok = bs_db_begin(db, error);
    if (!ok)
        return false;
    sqlite3_stmt *st;
    const char *const sqls[] = {set_sql, "DELETE FROM track_choice WHERE key = ?1 AND audio_lang IS NULL "
                                         "AND sub_kind IS NULL"};
    for (size_t i = 0; ok && i < 2; i++) {
        ok = sqlite3_prepare_v2(db, sqls[i], -1, &st, NULL) == SQLITE_OK;
        if (ok) {
            bs_db_bind_text(st, 1, key);
            ok = sqlite3_step(st) == SQLITE_DONE;
            sqlite3_finalize(st);
        }
    }
    if (!ok) {
        *error = bs_xasprintf("state.db: forgetting the %s of %s: %s", what, key, sqlite3_errmsg(db));
        bs_db_rollback(db);
        return false;
    }
    return bs_db_commit(db, error);
}

bool bs_state_forget_audio(sqlite3 *db, const char *key, char **error)
{
    return forget(db, key, "UPDATE track_choice SET audio_lang = NULL WHERE key = ?1", "audio", error);
}

bool bs_state_hdr_off(sqlite3 *db, const char *key)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM hdr_choice WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return false;
    bs_db_bind_text(st, 1, key);
    bool off = sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return off;
}

bool bs_state_remember_hdr(sqlite3 *db, const char *key, bool off, char **error)
{
    sqlite3_stmt *st;
    bool ok = sqlite3_prepare_v2(db,
                                 off ? "INSERT INTO hdr_choice (key) VALUES (?1) ON CONFLICT(key) DO NOTHING"
                                     : "DELETE FROM hdr_choice WHERE key = ?1",
                                 -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        bs_db_bind_text(st, 1, key);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
    }
    if (!ok)
        *error = bs_xasprintf("state.db: remembering HDR %s for %s: %s", off ? "off" : "on", key, sqlite3_errmsg(db));
    return ok;
}

bool bs_state_forget_subtitles(sqlite3 *db, const char *key, char **error)
{
    return forget(db, key, "UPDATE track_choice SET sub_lang = NULL, sub_kind = NULL WHERE key = ?1", "subtitles",
                  error);
}

char *bs_state_info(sqlite3 *db, const char *key)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT value FROM state.store_info WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return NULL;
    bs_db_bind_text(st, 1, key);
    char *out = sqlite3_step(st) == SQLITE_ROW ? bs_db_column_dup(st, 0) : NULL;
    sqlite3_finalize(st);
    return out;
}

bool bs_state_set_info(sqlite3 *db, const char *key, const char *value)
{
    sqlite3_stmt *st;
    const char *sql = value ? "INSERT OR REPLACE INTO state.store_info (key, value) VALUES (?1, ?2)"
                            : "DELETE FROM state.store_info WHERE key = ?1";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return false;
    bs_db_bind_text(st, 1, key);
    if (value)
        bs_db_bind_text(st, 2, value);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}
