#include "core/store/state.h"

#include "core/store/db.h"
#include "core/util.h"

/* What state.db knows about one Movie; -1 stands for NULL. */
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

/* The Arrival rules, as a pure step from the previous row to the next. */
static arrival_row after_sighting(arrival_row prev, const bs_movie *m, int64_t now_ms)
{
    arrival_row next = prev.known ? prev : (arrival_row){.arrival_ms = -1, .last_seen_without_file_ms = -1};
    next.known = true;
    if (!m->has_file) {
        next.has_file = false;
        next.last_seen_without_file_ms = now_ms;
        return next;
    }
    next.has_file = true;
    if (prev.known && prev.has_file && prev.arrival_ms >= 0)
        return next; /* an upgrade, or nothing new: Arrival stays */
    int64_t added = m->file_date_added_ms >= 0 ? m->file_date_added_ms : now_ms;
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

bool bs_state_record_movie_sightings(sqlite3 *db, const bs_movie_list *movies, int64_t now_ms, char **error)
{
    *error = NULL;
    sqlite3_stmt *get = NULL, *put = NULL;
    bool ok = sqlite3_prepare_v2(db,
                                 "SELECT has_file, arrival_ms, last_seen_without_file_ms FROM movie_arrival"
                                 " WHERE key = ?1",
                                 -1, &get, NULL) == SQLITE_OK &&
              sqlite3_prepare_v2(db,
                                 "INSERT OR REPLACE INTO movie_arrival"
                                 " (key, has_file, arrival_ms, last_seen_without_file_ms) VALUES (?1, ?2, ?3, ?4)",
                                 -1, &put, NULL) == SQLITE_OK;
    for (size_t i = 0; ok && i < movies->count; i++) {
        const bs_movie *m = &movies->items[i];
        arrival_row prev = {0};
        bs_db_bind_text(get, 1, m->key);
        int rc = sqlite3_step(get);
        if (rc == SQLITE_ROW)
            prev = (arrival_row){
                .known = true,
                .has_file = sqlite3_column_int(get, 0) != 0,
                .arrival_ms = column_or(get, 1, -1),
                .last_seen_without_file_ms = column_or(get, 2, -1),
            };
        ok = rc == SQLITE_ROW || rc == SQLITE_DONE;
        sqlite3_reset(get);
        if (!ok)
            break;
        arrival_row next = after_sighting(prev, m, now_ms);
        bs_db_bind_text(put, 1, m->key);
        sqlite3_bind_int(put, 2, next.has_file);
        bind_or_null(put, 3, next.arrival_ms);
        bind_or_null(put, 4, next.last_seen_without_file_ms);
        ok = sqlite3_step(put) == SQLITE_DONE;
        sqlite3_reset(put);
    }
    if (!ok)
        *error = bs_xasprintf("state.db: recording Arrival: %s", sqlite3_errmsg(db));
    sqlite3_finalize(get);
    sqlite3_finalize(put);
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
