#include "core/store/catalog.h"

#include <stdlib.h>
#include <string.h>

#include "core/path_map.h"
#include "core/store/db.h"

static const char upsert_sql[] =
    "INSERT INTO movie (key, radarr_id, tmdb_id, imdb_id, title, sort_title, original_title,"
    " alternate_titles, year, overview, runtime_min, rating, genres, certification, monitored,"
    " has_file, file_path, file_size, file_date_added_ms, poster_token, fanart_token, clearlogo_token,"
    " raw_json)"
    " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18, ?19, ?20,"
    " ?21, ?22, ?23)"
    " ON CONFLICT (key) DO UPDATE SET radarr_id = excluded.radarr_id, tmdb_id = excluded.tmdb_id,"
    " imdb_id = excluded.imdb_id, title = excluded.title, sort_title = excluded.sort_title,"
    " original_title = excluded.original_title, alternate_titles = excluded.alternate_titles,"
    " year = excluded.year, overview = excluded.overview, runtime_min = excluded.runtime_min,"
    " rating = excluded.rating, genres = excluded.genres, certification = excluded.certification,"
    " monitored = excluded.monitored, has_file = excluded.has_file, file_path = excluded.file_path,"
    " file_size = excluded.file_size, file_date_added_ms = excluded.file_date_added_ms,"
    " poster_token = excluded.poster_token, fanart_token = excluded.fanart_token,"
    " clearlogo_token = excluded.clearlogo_token, raw_json = excluded.raw_json"
    " WHERE movie.raw_json IS NOT excluded.raw_json";

static void bind_optional_int(sqlite3_stmt *st, int index, int64_t value, bool present)
{
    if (present)
        sqlite3_bind_int64(st, index, value);
    else
        sqlite3_bind_null(st, index);
}

static void bind_movie(sqlite3_stmt *st, const bs_movie *m)
{
    bs_db_bind_text(st, 1, m->key);
    sqlite3_bind_int64(st, 2, m->radarr_id);
    bind_optional_int(st, 3, m->tmdb_id, m->tmdb_id > 0);
    bs_db_bind_text(st, 4, m->imdb_id);
    bs_db_bind_text(st, 5, m->title);
    bs_db_bind_text(st, 6, m->sort_title);
    bs_db_bind_text(st, 7, m->original_title);
    bs_db_bind_text(st, 8, m->alternate_titles_json);
    bind_optional_int(st, 9, m->year, m->year > 0);
    bs_db_bind_text(st, 10, m->overview);
    bind_optional_int(st, 11, m->runtime_min, m->runtime_min > 0);
    if (m->rating >= 0)
        sqlite3_bind_double(st, 12, m->rating);
    else
        sqlite3_bind_null(st, 12);
    bs_db_bind_text(st, 13, m->genres_json);
    bs_db_bind_text(st, 14, m->certification);
    sqlite3_bind_int(st, 15, m->monitored);
    sqlite3_bind_int(st, 16, m->has_file);
    bs_db_bind_text(st, 17, m->file_path);
    bind_optional_int(st, 18, m->file_size, m->has_file);
    bind_optional_int(st, 19, m->file_date_added_ms, m->file_date_added_ms >= 0);
    bs_db_bind_text(st, 20, m->poster_token);
    bs_db_bind_text(st, 21, m->fanart_token);
    bs_db_bind_text(st, 22, m->clearlogo_token);
    bs_db_bind_text(st, 23, m->raw_json);
}

static int compare_keys(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static bool fail(sqlite3 *db, char **error, const char *what)
{
    *error = bs_xasprintf("catalog.db: %s: %s", what, sqlite3_errmsg(db));
    return false;
}

/* Runs each `deletes` statement (bound to ?1 = key) for every key the
 * `select` lists that isn't in `keys`, and pushes those keys onto
 * `changed`. */
static bool delete_removed(sqlite3 *db, const char **keys, size_t count, const char *select,
                           const char *const *deletes, size_t delete_count, const char *what, bs_ptr_list *changed,
                           char **error)
{
    qsort(keys, count, sizeof *keys, compare_keys);
    bs_ptr_list removed = {0};
    sqlite3_stmt *st;
    bool ok = sqlite3_prepare_v2(db, select, -1, &st, NULL) == SQLITE_OK;
    int rc = SQLITE_DONE;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *key = (const char *)sqlite3_column_text(st, 0);
        if (!bsearch(&key, keys, count, sizeof *keys, compare_keys))
            bs_ptr_list_push(&removed, bs_xstrdup(key));
    }
    ok = ok && rc == SQLITE_DONE;
    sqlite3_finalize(st);
    if (!ok) {
        bs_ptr_list_clear(&removed, free);
        return fail(db, error, what);
    }
    for (size_t d = 0; ok && d < delete_count; d++) {
        ok = sqlite3_prepare_v2(db, deletes[d], -1, &st, NULL) == SQLITE_OK;
        for (size_t i = 0; ok && i < removed.count; i++) {
            bs_db_bind_text(st, 1, removed.items[i]);
            ok = sqlite3_step(st) == SQLITE_DONE;
            sqlite3_reset(st);
        }
        sqlite3_finalize(st);
    }
    if (!ok) {
        bs_ptr_list_clear(&removed, free);
        return fail(db, error, what);
    }
    for (size_t i = 0; i < removed.count; i++)
        bs_ptr_list_push(changed, removed.items[i]);
    bs_ptr_list_clear(&removed, NULL);
    return true;
}

static bool delete_removed_movies(sqlite3 *db, const bs_movie_list *movies, bs_ptr_list *changed, char **error)
{
    const char **keys = bs_xcalloc(movies->count + 1, sizeof *keys);
    for (size_t i = 0; i < movies->count; i++)
        keys[i] = movies->items[i].key;
    static const char *const deletes[] = {"DELETE FROM movie WHERE key = ?1"};
    bool ok = delete_removed(db, keys, movies->count, "SELECT key FROM movie", deletes, 1, "removing movies", changed,
                             error);
    free(keys);
    return ok;
}

bool bs_catalog_replace_movies(sqlite3 *db, const bs_movie_list *movies, bs_ptr_list *changed, char **error)
{
    *error = NULL;
    if (!delete_removed_movies(db, movies, changed, error))
        return false;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, upsert_sql, -1, &st, NULL) != SQLITE_OK)
        return fail(db, error, "preparing the movie upsert");
    for (size_t i = 0; i < movies->count; i++) {
        bind_movie(st, &movies->items[i]);
        if (sqlite3_step(st) != SQLITE_DONE) {
            sqlite3_finalize(st);
            return fail(db, error, "writing a movie");
        }
        if (sqlite3_changes(db) > 0)
            bs_ptr_list_push(changed, bs_xstrdup(movies->items[i].key));
        sqlite3_reset(st);
        sqlite3_clear_bindings(st);
    }
    sqlite3_finalize(st);
    return true;
}

/* ---- Series --------------------------------------------------------------- */

static const char series_upsert_sql[] =
    "INSERT INTO series (key, sonarr_id, tvdb_id, title, sort_title, alternate_titles, year, overview,"
    " runtime_min, rating, genres, certification, network, status, monitored, stats, poster_token, fanart_token,"
    " clearlogo_token, raw_json)"
    " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16, ?17, ?18, ?19, ?20)"
    " ON CONFLICT (key) DO UPDATE SET sonarr_id = excluded.sonarr_id, tvdb_id = excluded.tvdb_id,"
    " title = excluded.title, sort_title = excluded.sort_title, alternate_titles = excluded.alternate_titles,"
    " year = excluded.year, overview = excluded.overview, runtime_min = excluded.runtime_min,"
    " rating = excluded.rating, genres = excluded.genres, certification = excluded.certification,"
    " network = excluded.network, status = excluded.status, monitored = excluded.monitored,"
    " poster_token = excluded.poster_token, fanart_token = excluded.fanart_token,"
    " clearlogo_token = excluded.clearlogo_token, raw_json = excluded.raw_json"
    " WHERE series.raw_json IS NOT excluded.raw_json";

/* The statistics alone, kept apart from the upsert: they move when a Series
 * is marked to be fetched (NULL) and when its Episodes are stored, and that
 * is not a change the screens or the art can show. A real change in
 * Sonarr's statistics is part of raw_json, so the upsert sees it. */
static const char series_stats_sql[] = "UPDATE series SET stats = ?2 WHERE key = ?1 AND stats IS NOT ?2";

static void bind_series(sqlite3_stmt *st, const bs_series *s)
{
    bs_db_bind_text(st, 1, s->key);
    sqlite3_bind_int64(st, 2, s->sonarr_id);
    sqlite3_bind_int64(st, 3, s->tvdb_id);
    bs_db_bind_text(st, 4, s->title);
    bs_db_bind_text(st, 5, s->sort_title);
    bs_db_bind_text(st, 6, s->alternate_titles_json);
    bind_optional_int(st, 7, s->year, s->year > 0);
    bs_db_bind_text(st, 8, s->overview);
    bind_optional_int(st, 9, s->runtime_min, s->runtime_min > 0);
    if (s->rating >= 0)
        sqlite3_bind_double(st, 10, s->rating);
    else
        sqlite3_bind_null(st, 10);
    bs_db_bind_text(st, 11, s->genres_json);
    bs_db_bind_text(st, 12, s->certification);
    bs_db_bind_text(st, 13, s->network);
    bs_db_bind_text(st, 14, s->status);
    sqlite3_bind_int(st, 15, s->monitored);
    bs_db_bind_text(st, 16, s->stats);
    bs_db_bind_text(st, 17, s->poster_token);
    bs_db_bind_text(st, 18, s->fanart_token);
    bs_db_bind_text(st, 19, s->clearlogo_token);
    bs_db_bind_text(st, 20, s->raw_json);
}

bool bs_catalog_replace_series(sqlite3 *db, const bs_series_list *series, bs_ptr_list *changed, char **error)
{
    *error = NULL;
    const char **keys = bs_xcalloc(series->count + 1, sizeof *keys);
    for (size_t i = 0; i < series->count; i++)
        keys[i] = series->items[i].key;
    static const char *const deletes[] = {
        "DELETE FROM episode WHERE series_key = ?1",
        "DELETE FROM episode_file WHERE series_key = ?1",
        "DELETE FROM series WHERE key = ?1",
    };
    bool ok = delete_removed(db, keys, series->count, "SELECT key FROM series", deletes, 3, "removing series",
                             changed, error);
    free(keys);
    if (!ok)
        return false;
    sqlite3_stmt *st = NULL, *stats = NULL;
    if (sqlite3_prepare_v2(db, series_upsert_sql, -1, &st, NULL) != SQLITE_OK ||
        sqlite3_prepare_v2(db, series_stats_sql, -1, &stats, NULL) != SQLITE_OK) {
        sqlite3_finalize(st);
        return fail(db, error, "preparing the series upsert");
    }
    for (size_t i = 0; i < series->count; i++) {
        const bs_series *s = &series->items[i];
        bind_series(st, s);
        if (sqlite3_step(st) != SQLITE_DONE) {
            sqlite3_finalize(st);
            sqlite3_finalize(stats);
            return fail(db, error, "writing a series");
        }
        if (sqlite3_changes(db) > 0)
            bs_ptr_list_push(changed, bs_xstrdup(s->key));
        sqlite3_reset(st);
        sqlite3_clear_bindings(st);
        bs_db_bind_text(stats, 1, s->key);
        bs_db_bind_text(stats, 2, s->stats);
        if (sqlite3_step(stats) != SQLITE_DONE) {
            sqlite3_finalize(st);
            sqlite3_finalize(stats);
            return fail(db, error, "writing a series' statistics");
        }
        sqlite3_reset(stats);
        sqlite3_clear_bindings(stats);
    }
    sqlite3_finalize(st);
    sqlite3_finalize(stats);
    return true;
}

static bool run_keyed(sqlite3 *db, const char *sql, const char *key)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return false;
    bs_db_bind_text(st, 1, key);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

static int64_t count_keyed(sqlite3 *db, const char *sql, const char *key)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return -1;
    bs_db_bind_text(st, 1, key);
    int64_t n = sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int64(st, 0) : -1;
    sqlite3_finalize(st);
    return n;
}

/* Whether the catalog already holds exactly `list` for its Series: the same
 * Episodes and files, each with the same raw JSON (which every extracted
 * column comes from). A full sweep re-fetches every Series, and most are
 * unchanged: this keeps it from rewriting them (ticket 17). */
static bool episodes_unchanged(sqlite3 *db, const bs_episode_list *list)
{
    if (count_keyed(db, "SELECT count(*) FROM episode WHERE series_key = ?1", list->series_key) !=
            (int64_t)list->count ||
        count_keyed(db, "SELECT count(*) FROM episode_file WHERE series_key = ?1", list->series_key) !=
            (int64_t)list->file_count)
        return false;
    sqlite3_stmt *ep = NULL, *file = NULL;
    bool same = sqlite3_prepare_v2(db, "SELECT raw_json FROM episode WHERE key = ?1 AND series_key = ?2", -1, &ep,
                                   NULL) == SQLITE_OK &&
                sqlite3_prepare_v2(db, "SELECT raw_json FROM episode_file WHERE sonarr_id = ?1 AND series_key = ?2",
                                   -1, &file, NULL) == SQLITE_OK;
    for (size_t i = 0; same && i < list->count; i++) {
        bs_db_bind_text(ep, 1, list->items[i].key);
        bs_db_bind_text(ep, 2, list->series_key);
        const char *raw = sqlite3_step(ep) == SQLITE_ROW ? (const char *)sqlite3_column_text(ep, 0) : NULL;
        same = raw && list->items[i].raw_json && strcmp(raw, list->items[i].raw_json) == 0;
        sqlite3_reset(ep);
    }
    for (size_t i = 0; same && i < list->file_count; i++) {
        sqlite3_bind_int64(file, 1, list->files[i].sonarr_id);
        bs_db_bind_text(file, 2, list->series_key);
        const char *raw = sqlite3_step(file) == SQLITE_ROW ? (const char *)sqlite3_column_text(file, 0) : NULL;
        same = raw && list->files[i].raw_json && strcmp(raw, list->files[i].raw_json) == 0;
        sqlite3_reset(file);
    }
    sqlite3_finalize(ep);
    sqlite3_finalize(file);
    return same;
}

static void count_write(sqlite3 *db);

bool bs_catalog_replace_episodes(sqlite3 *db, const bs_episode_list *list, bool *changed, char **error)
{
    *error = NULL;
    *changed = !episodes_unchanged(db, list);
    if (!*changed)
        return true;
    /* An Episode mark spreads to the Episodes on the marked file, and the
     * rows below may move an Episode on or off it while the file (and so
     * the mark) stays: the marks are read again (Codex R2D1). */
    count_write(db);
    if (!run_keyed(db, "DELETE FROM episode WHERE series_key = ?1", list->series_key) ||
        !run_keyed(db, "DELETE FROM episode_file WHERE series_key = ?1", list->series_key))
        return fail(db, error, "clearing a series' episodes");
    sqlite3_stmt *ep = NULL, *file = NULL;
    bool ok =
        sqlite3_prepare_v2(db,
                           "INSERT OR REPLACE INTO episode (key, series_key, sonarr_id, tvdb_id, season, number, title,"
                           " air_date, air_ms, runtime_min, overview, monitored, episode_file_id, raw_json)"
                           " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14)",
                           -1, &ep, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(db,
                           "INSERT OR REPLACE INTO episode_file (sonarr_id, series_key, path, size, date_added_ms,"
                           " raw_json) VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
                           -1, &file, NULL) == SQLITE_OK;
    for (size_t i = 0; ok && i < list->count; i++) {
        const bs_episode *e = &list->items[i];
        bs_db_bind_text(ep, 1, e->key);
        bs_db_bind_text(ep, 2, list->series_key);
        sqlite3_bind_int64(ep, 3, e->sonarr_id);
        bind_optional_int(ep, 4, e->tvdb_id, e->tvdb_id > 0);
        sqlite3_bind_int(ep, 5, e->season);
        sqlite3_bind_int(ep, 6, e->number);
        bs_db_bind_text(ep, 7, e->title);
        bs_db_bind_text(ep, 8, e->air_date);
        bind_optional_int(ep, 9, e->air_ms, e->air_ms >= 0);
        bind_optional_int(ep, 10, e->runtime_min, e->runtime_min > 0);
        bs_db_bind_text(ep, 11, e->overview);
        sqlite3_bind_int(ep, 12, e->monitored);
        bind_optional_int(ep, 13, e->file_id, e->file_id > 0);
        bs_db_bind_text(ep, 14, e->raw_json);
        ok = sqlite3_step(ep) == SQLITE_DONE;
        sqlite3_reset(ep);
        sqlite3_clear_bindings(ep);
    }
    for (size_t i = 0; ok && i < list->file_count; i++) {
        const bs_episode_file *f = &list->files[i];
        sqlite3_bind_int64(file, 1, f->sonarr_id);
        bs_db_bind_text(file, 2, list->series_key);
        bs_db_bind_text(file, 3, f->path);
        sqlite3_bind_int64(file, 4, f->size);
        bind_optional_int(file, 5, f->date_added_ms, f->date_added_ms >= 0);
        bs_db_bind_text(file, 6, f->raw_json);
        ok = sqlite3_step(file) == SQLITE_DONE;
        sqlite3_reset(file);
        sqlite3_clear_bindings(file);
    }
    if (!ok)
        fail(db, error, "writing episodes");
    sqlite3_finalize(ep);
    sqlite3_finalize(file);
    return ok;
}

bool bs_catalog_want_series(sqlite3 *db, const int64_t *sonarr_ids, size_t count, char **error)
{
    *error = NULL;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "UPDATE main.series SET stats = NULL WHERE sonarr_id = ?1 AND stats IS NOT NULL", -1,
                           &st, NULL) != SQLITE_OK)
        return fail(db, error, "marking series to fetch");
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        sqlite3_bind_int64(st, 1, sonarr_ids[i]);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_reset(st);
    }
    if (!ok)
        fail(db, error, "marking series to fetch");
    sqlite3_finalize(st);
    return ok;
}

char *bs_catalog_series_stats(sqlite3 *db, const char *key)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT stats FROM series WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return NULL;
    bs_db_bind_text(st, 1, key);
    char *out = sqlite3_step(st) == SQLITE_ROW ? bs_db_column_dup(st, 0) : NULL;
    sqlite3_finalize(st);
    return out;
}

/* A time in store_info under `prefix` + `source`. */
static bool record_ms(sqlite3 *db, const char *prefix, const char *source, int64_t ms)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO main.store_info (key, value) VALUES (?1, ?2)", -1, &st, NULL) !=
        SQLITE_OK)
        return false;
    char *key = bs_xasprintf("%s%s", prefix, source);
    char *value = bs_xasprintf("%lld", (long long)ms);
    bs_db_bind_text(st, 1, key);
    bs_db_bind_text(st, 2, value);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    free(key);
    free(value);
    return ok;
}

static bool read_ms(sqlite3 *db, const char *prefix, const char *source, int64_t *ms)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT value FROM main.store_info WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return false;
    char *key = bs_xasprintf("%s%s", prefix, source);
    bs_db_bind_text(st, 1, key);
    bool found = sqlite3_step(st) == SQLITE_ROW;
    if (found)
        *ms = (int64_t)strtoll((const char *)sqlite3_column_text(st, 0), NULL, 10);
    sqlite3_finalize(st);
    free(key);
    return found;
}

bool bs_catalog_record_sync(sqlite3 *db, const char *source, int64_t now_ms)
{
    return record_ms(db, "last_sync_", source, now_ms);
}

bool bs_catalog_last_sync(sqlite3 *db, const char *source, int64_t *ms) { return read_ms(db, "last_sync_", source, ms); }

bool bs_catalog_record_full_sweep(sqlite3 *db, const char *source, int64_t now_ms)
{
    return record_ms(db, "last_full_sweep_", source, now_ms);
}

bool bs_catalog_last_full_sweep(sqlite3 *db, const char *source, int64_t *ms)
{
    return read_ms(db, "last_full_sweep_", source, ms);
}

char *bs_catalog_info(sqlite3 *db, const char *key)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT value FROM main.store_info WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return NULL;
    bs_db_bind_text(st, 1, key);
    char *out = sqlite3_step(st) == SQLITE_ROW ? bs_db_column_dup(st, 0) : NULL;
    sqlite3_finalize(st);
    return out;
}

bool bs_catalog_set_info(sqlite3 *db, const char *key, const char *value)
{
    sqlite3_stmt *st;
    const char *sql = value ? "INSERT OR REPLACE INTO main.store_info (key, value) VALUES (?1, ?2)"
                            : "DELETE FROM main.store_info WHERE key = ?1";
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return false;
    bs_db_bind_text(st, 1, key);
    if (value)
        bs_db_bind_text(st, 2, value);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

static bool has_rows(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return false;
    bool out = sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return out;
}

bool bs_catalog_has_movies(sqlite3 *db) { return has_rows(db, "SELECT 1 FROM main.movie LIMIT 1"); }
bool bs_catalog_has_series(sqlite3 *db) { return has_rows(db, "SELECT 1 FROM main.series LIMIT 1"); }

void bs_catalog_movie_file_paths(sqlite3 *db, bs_ptr_list *paths)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(
            db, "SELECT file_path FROM movie WHERE has_file = 1 AND file_path IS NOT NULL ORDER BY sort_title", -1,
            &st, NULL) != SQLITE_OK)
        return;
    while (sqlite3_step(st) == SQLITE_ROW)
        bs_ptr_list_push(paths, bs_db_column_dup(st, 0));
    sqlite3_finalize(st);
}

void bs_catalog_series_sample_paths(sqlite3 *db, bs_ptr_list *paths)
{
    /* One search of episode_file_series per Series, no sort inside it. */
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db,
                           "SELECT (SELECT f.path FROM episode_file f"
                           "        WHERE f.series_key = s.key AND f.path IS NOT NULL"
                           "        ORDER BY f.sonarr_id LIMIT 1)"
                           " FROM series s ORDER BY s.sort_title",
                           -1, &st, NULL) != SQLITE_OK)
        return;
    while (sqlite3_step(st) == SQLITE_ROW)
        if (sqlite3_column_type(st, 0) != SQLITE_NULL)
            bs_ptr_list_push(paths, bs_db_column_dup(st, 0));
    sqlite3_finalize(st);
}

/* ---- Unplayable ------------------------------------------------------------------ */

#define WRITES_NAME "bs_unplayable_writes"

/* The connection's write counter (bs_catalog_unplayable_writes), made on first use. */
static int64_t *writes_of(sqlite3 *db)
{
    int64_t *n = sqlite3_get_clientdata(db, WRITES_NAME);
    if (!n) {
        n = bs_xcalloc(1, sizeof *n);
        if (sqlite3_set_clientdata(db, WRITES_NAME, n, free) != SQLITE_OK)
            return NULL; /* SQLite has freed it */
    }
    return n;
}

static void count_write(sqlite3 *db)
{
    int64_t *n = writes_of(db);
    if (n)
        (*n)++;
}

int64_t bs_catalog_unplayable_writes(sqlite3 *db)
{
    const int64_t *n = writes_of(db);
    return n ? *n : 0;
}

bool bs_catalog_set_unplayable(sqlite3 *db, const bs_unplayable_file *file, const char *reason, const char *detail,
                               char **error)
{
    sqlite3_stmt *st;
    int rc = sqlite3_prepare_v2(db,
                                "INSERT OR REPLACE INTO unplayable"
                                " (path, size, date_added_ms, reason, detail, kind, key, source_path)"
                                " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)",
                                -1, &st, NULL);
    if (rc == SQLITE_OK) {
        bs_db_bind_text(st, 1, file->path);
        sqlite3_bind_int64(st, 2, file->size);
        sqlite3_bind_int64(st, 3, file->date_added_ms);
        bs_db_bind_text(st, 4, reason);
        bs_db_bind_text(st, 5, detail);
        bs_db_bind_text(st, 6, file->episode ? "episode" : "movie");
        bs_db_bind_text(st, 7, file->key);
        bs_db_bind_text(st, 8, file->source_path);
        rc = sqlite3_step(st);
        sqlite3_finalize(st);
    }
    if (rc != SQLITE_DONE) {
        *error = bs_xasprintf("can't record that %s is Unplayable: %s", file->path, sqlite3_errmsg(db));
        return false;
    }
    count_write(db);
    return true;
}

bool bs_catalog_clear_unplayable(sqlite3 *db, const char *path, bool *cleared, char **error)
{
    *cleared = false;
    sqlite3_stmt *st;
    int rc = sqlite3_prepare_v2(db, "DELETE FROM unplayable WHERE path = ?1", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        bs_db_bind_text(st, 1, path);
        rc = sqlite3_step(st);
        sqlite3_finalize(st);
    }
    if (rc != SQLITE_DONE) {
        *error = bs_xasprintf("can't clear the Unplayable mark on %s: %s", path, sqlite3_errmsg(db));
        return false;
    }
    *cleared = sqlite3_changes(db) > 0;
    if (*cleared)
        count_write(db);
    return true;
}

/* A mark counts only while the catalog's file is the one that failed: the
 * same Movie or Episode, source path, size and dateAdded. On an empty
 * table each is a no-op. */
static const char prune_movies_sql[] =
    "DELETE FROM unplayable"
    " WHERE kind = 'movie'"
    "   AND NOT EXISTS (SELECT 1 FROM movie m"
    "                    WHERE m.key = unplayable.key AND m.has_file = 1"
    "                      AND m.file_path = unplayable.source_path"
    "                      AND coalesce(m.file_size, -1) = unplayable.size"
    "                      AND coalesce(m.file_date_added_ms, -1) = unplayable.date_added_ms)";

static const char prune_episodes_sql[] =
    "DELETE FROM unplayable"
    " WHERE kind = 'episode'"
    "   AND NOT EXISTS (SELECT 1 FROM episode p"
    "                     JOIN episode_file f ON f.sonarr_id = p.episode_file_id AND f.series_key = p.series_key"
    "                    WHERE p.key = unplayable.key"
    "                      AND f.path = unplayable.source_path"
    "                      AND coalesce(f.size, -1) = unplayable.size"
    "                      AND coalesce(f.date_added_ms, -1) = unplayable.date_added_ms)";

bool bs_catalog_prune_unplayable(sqlite3 *db, bool episodes, char **error)
{
    if (sqlite3_exec(db, episodes ? prune_episodes_sql : prune_movies_sql, NULL, NULL, NULL) != SQLITE_OK) {
        *error = bs_xasprintf("pruning the Unplayable marks: %s", sqlite3_errmsg(db));
        return false;
    }
    if (sqlite3_changes(db) > 0)
        count_write(db);
    return true;
}

bool bs_catalog_revalidate_unplayable(sqlite3 *db, const bs_path_rule *rules, size_t count, char **error)
{
    sqlite3_stmt *st = NULL, *del = NULL;
    bool ok = sqlite3_prepare_v2(db, "SELECT rowid, kind, source_path, path FROM unplayable", -1, &st, NULL) ==
                  SQLITE_OK &&
              sqlite3_prepare_v2(db, "DELETE FROM unplayable WHERE rowid = ?1", -1, &del, NULL) == SQLITE_OK;
    bool deleted = false;
    while (ok) {
        int rc = sqlite3_step(st);
        if (rc == SQLITE_DONE)
            break;
        if (rc != SQLITE_ROW) {
            ok = false;
            break;
        }
        const char *kind = (const char *)sqlite3_column_text(st, 1);
        const char *source_path = (const char *)sqlite3_column_text(st, 2);
        const char *path = (const char *)sqlite3_column_text(st, 3);
        bs_source_scope source = kind && strcmp(kind, "episode") == 0 ? BS_SOURCE_SONARR : BS_SOURCE_RADARR;
        char *mapped = source_path ? bs_path_map(rules, count, source, source_path, NULL) : NULL;
        bool same = mapped && path && strcmp(mapped, path) == 0;
        free(mapped);
        if (same)
            continue;
        sqlite3_bind_int64(del, 1, sqlite3_column_int64(st, 0));
        ok = sqlite3_step(del) == SQLITE_DONE;
        sqlite3_reset(del);
        deleted = true;
    }
    if (!ok)
        *error = bs_xasprintf("checking the Unplayable marks against [[path_map]]: %s", sqlite3_errmsg(db));
    sqlite3_finalize(st);
    sqlite3_finalize(del);
    if (deleted)
        count_write(db);
    return ok;
}
