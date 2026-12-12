#include "core/library.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/artwork.h"
#include "core/log.h"
#include "core/store/db.h"
#include "core/util.h"

/* The one place Library membership is decided for Movies. */
#define MOVIE_IN_LIBRARY "has_file = 1" /* on the movie table, aliased m */

void bs_library_movie_free(bs_library_movie *m)
{
    free(m->key);
    free(m->title);
    free(m->poster);
    free(m->fanart);
    free(m->clearlogo);
    *m = (bs_library_movie){0};
}

void bs_library_movie_details_clear(bs_library_movie_details *d)
{
    free(d->overview);
    free(d->certification);
    *d = (bs_library_movie_details){.rating = -1};
}

void bs_library_movies_clear(bs_library_movies *movies)
{
    for (size_t i = 0; i < movies->count; i++)
        bs_library_movie_free(&movies->items[i]);
    free(movies->items);
    *movies = (bs_library_movies){0};
}

double bs_watch_progress(const bs_watch_state *ws, int runtime_min)
{
    int64_t length = ws->duration_ms > 0 ? ws->duration_ms : (int64_t)runtime_min * 60000;
    if (ws->resume_ms <= 0 || length <= 0)
        return 0;
    double f = (double)ws->resume_ms / (double)length;
    return f > 1 ? 1 : f;
}

static int64_t column_int_or_zero(sqlite3_stmt *st, int col)
{
    return sqlite3_column_type(st, col) == SQLITE_NULL ? 0 : sqlite3_column_int64(st, col);
}

/* An image handle (core/artwork.h) for a token column, or NULL when Radarr
 * has no such image. */
static char *movie_image_handle(int64_t radarr_id, const char *role, sqlite3_stmt *st, int col)
{
    const unsigned char *token = sqlite3_column_text(st, col);
    return token ? bs_artwork_radarr_handle(radarr_id, role, (const char *)token) : NULL;
}

/* The columns every Movie query starts with (read by read_movie), then
 * the page details. */
#define MOVIE_COLUMNS                                                                      \
    "m.key, m.title, m.year, m.radarr_id, m.poster_token, m.fanart_token, m.clearlogo_token,"   \
    " m.runtime_min, w.watched, w.resume_ms, w.duration_ms,"                               \
    " m.overview, m.rating, m.certification, m.sort_title"
#define MOVIE_FROM " FROM movie m LEFT JOIN watch_state w ON w.key = m.key"

static void read_movie(sqlite3_stmt *st, bs_library_movie *m)
{
    int64_t radarr_id = sqlite3_column_int64(st, 3);
    *m = (bs_library_movie){
        .key = bs_db_column_dup(st, 0),
        .title = bs_db_column_dup(st, 1),
        .year = sqlite3_column_int(st, 2),
        .radarr_id = radarr_id,
        .poster = movie_image_handle(radarr_id, "poster", st, 4),
        .fanart = movie_image_handle(radarr_id, "fanart", st, 5),
        .clearlogo = movie_image_handle(radarr_id, "clearlogo", st, 6),
        .runtime_min = sqlite3_column_int(st, 7),
        .watch = {
            .watched = sqlite3_column_int(st, 8) != 0,
            .resume_ms = column_int_or_zero(st, 9),
            .duration_ms = column_int_or_zero(st, 10),
        },
        .letter = bs_library_letter_of((const char *)sqlite3_column_text(st, 14)),
    };
    /* No poster: a generated title card stands in for it. */
    if (!m->poster)
        m->poster = bs_artwork_title_card_handle(m->key, m->title, m->year);
}

/* The A–Z order, which also breaks ties in the others. */
#define MOVIE_AZ "m.sort_title COLLATE NOCASE, m.title COLLATE NOCASE, m.key"

static const char *movie_order(bs_grid_sort sort)
{
    switch (sort) {
    case BS_SORT_RECENT:
        return "coalesce(ma.arrival_ms, 0) DESC, " MOVIE_AZ;
    case BS_SORT_YEAR:
        return "coalesce(m.year, 0) DESC, " MOVIE_AZ;
    case BS_SORT_RATING:
        return "m.rating IS NULL, m.rating DESC, " MOVIE_AZ;
    case BS_SORT_AZ:
    default:
        return MOVIE_AZ;
    }
}

static bool query_movies(sqlite3 *db, const char *where, bs_grid_sort sort, bs_library_movies *out)
{
    *out = (bs_library_movies){0};
    sqlite3_stmt *st;
    char *sql = bs_xasprintf("SELECT " MOVIE_COLUMNS MOVIE_FROM " LEFT JOIN movie_arrival ma ON ma.key = m.key"
                             " WHERE %s ORDER BY %s",
                             where, movie_order(sort));
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
    free(sql);
    if (rc != SQLITE_OK) {
        BS_LOG_E("library", "Movies query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    size_t cap = 0;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (out->count == cap) {
            cap = cap ? cap * 2 : 64;
            out->items = bs_xrealloc(out->items, cap * sizeof *out->items);
        }
        read_movie(st, &out->items[out->count++]);
    }
    sqlite3_finalize(st);
    /* A read that stops early is a failure, not a shorter list. */
    if (rc != SQLITE_DONE) {
        BS_LOG_E("library", "Movies query failed: %s", sqlite3_errstr(rc));
        bs_library_movies_clear(out);
        return false;
    }
    return true;
}

bool bs_library_movie_get(sqlite3 *db, const char *key, bs_library_movie *movie, bs_library_movie_details *details)
{
    *movie = (bs_library_movie){0};
    *details = (bs_library_movie_details){.rating = -1};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT " MOVIE_COLUMNS MOVIE_FROM " WHERE m.key = ?1 AND m." MOVIE_IN_LIBRARY, -1,
                           &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Movie query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    bs_db_bind_text(st, 1, key);
    bool found = sqlite3_step(st) == SQLITE_ROW;
    if (found) {
        read_movie(st, movie);
        details->overview = bs_db_column_dup(st, 11);
        details->rating = sqlite3_column_type(st, 12) == SQLITE_NULL ? -1 : sqlite3_column_double(st, 12);
        details->certification = bs_db_column_dup(st, 13);
    }
    sqlite3_finalize(st);
    return found;
}

bs_watch_state bs_library_watch_state(sqlite3 *db, const char *key)
{
    bs_watch_state ws = {0};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT watched, resume_ms, duration_ms FROM watch_state WHERE key = ?1", -1, &st,
                           NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Watch State query failed: %s", sqlite3_errmsg(db));
        return ws;
    }
    bs_db_bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW)
        ws = (bs_watch_state){
            .watched = sqlite3_column_int(st, 0) != 0,
            .resume_ms = column_int_or_zero(st, 1),
            .duration_ms = column_int_or_zero(st, 2),
        };
    sqlite3_finalize(st);
    return ws;
}

bool bs_library_movies_az(sqlite3 *db, bs_library_movies *out)
{
    return query_movies(db, "m." MOVIE_IN_LIBRARY, BS_SORT_AZ, out);
}

bool bs_library_has_movies(sqlite3 *db)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM movie m WHERE m." MOVIE_IN_LIBRARY " LIMIT 1", -1, &st, NULL) != SQLITE_OK)
        return false;
    bool any = sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return any;
}

bool bs_library_movies_query(sqlite3 *db, bs_grid_prefs prefs, bs_library_movies *out)
{
    return query_movies(db, prefs.unwatched_only ? "m." MOVIE_IN_LIBRARY " AND coalesce(w.watched, 0) = 0"
                                                 : "m." MOVIE_IN_LIBRARY,
                        prefs.sort, out);
}

bool bs_catalog_movies_az(sqlite3 *db, bs_library_movies *out) { return query_movies(db, "1", BS_SORT_AZ, out); }

/* ---- Grid sort and filter preferences -------------------------------------- */

static const struct {
    const char *id, *label;
} sort_names[BS_SORT_COUNT] = {
    [BS_SORT_AZ] = {"az", "A–Z"},
    [BS_SORT_RECENT] = {"recent", "Recently Added"},
    [BS_SORT_YEAR] = {"year", "Year"},
    [BS_SORT_RATING] = {"rating", "Rating"},
};

const char *bs_grid_sort_label(bs_grid_sort sort)
{
    return sort_names[sort >= 0 && sort < BS_SORT_COUNT ? sort : 0].label;
}

const char *bs_grid_sort_id(bs_grid_sort sort) { return sort_names[sort >= 0 && sort < BS_SORT_COUNT ? sort : 0].id; }

bs_grid_prefs bs_library_grid_prefs(sqlite3 *db, const char *grid)
{
    bs_grid_prefs prefs = {0};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT sort, unwatched_only FROM grid_prefs WHERE grid = ?1", -1, &st, NULL) !=
        SQLITE_OK) {
        BS_LOG_E("library", "grid preferences query failed: %s", sqlite3_errmsg(db));
        return prefs;
    }
    bs_db_bind_text(st, 1, grid);
    if (sqlite3_step(st) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(st, 0);
        for (int s = 0; id && s < BS_SORT_COUNT; s++)
            if (strcmp(id, sort_names[s].id) == 0)
                prefs.sort = (bs_grid_sort)s;
        prefs.unwatched_only = sqlite3_column_int(st, 1) != 0;
    }
    sqlite3_finalize(st);
    return prefs;
}

char bs_library_letter_of(const char *sort_title)
{
    char c = sort_title ? sort_title[0] : 0;
    if (c >= 'a' && c <= 'z')
        return (char)(c - 'a' + 'A');
    return c >= 'A' && c <= 'Z' ? c : '#';
}

/* ---- Series and Episodes --------------------------------------------------- */

/* The one place Library membership is decided for Series (aliased s). */
#define SERIES_IN_LIBRARY                                                                  \
    "EXISTS (SELECT 1 FROM episode e WHERE e.series_key = s.key AND e.episode_file_id IS NOT NULL)"

void bs_library_series_free(bs_library_series *s)
{
    free(s->key);
    free(s->title);
    free(s->poster);
    free(s->fanart);
    free(s->clearlogo);
    *s = (bs_library_series){0};
}

void bs_library_series_details_clear(bs_library_series_details *d)
{
    free(d->overview);
    free(d->certification);
    *d = (bs_library_series_details){.rating = -1};
}

void bs_library_series_list_clear(bs_library_series_list *list)
{
    for (size_t i = 0; i < list->count; i++)
        bs_library_series_free(&list->items[i]);
    free(list->items);
    *list = (bs_library_series_list){0};
}

void bs_library_episodes_clear(bs_library_episodes *episodes)
{
    for (size_t i = 0; i < episodes->count; i++) {
        free(episodes->items[i].key);
        free(episodes->items[i].title);
        free(episodes->items[i].air_date);
    }
    free(episodes->items);
    *episodes = (bs_library_episodes){0};
}

static char *series_image_handle(int64_t sonarr_id, const char *role, sqlite3_stmt *st, int col)
{
    const unsigned char *token = sqlite3_column_text(st, col);
    return token ? bs_artwork_sonarr_handle(sonarr_id, role, (const char *)token) : NULL;
}

/* The columns every Series query starts with (read by read_series), then
 * the page details. */
/* Every regular Episode that has a file is Watched (the poster's tick, and
 * what the Unwatched filter leaves out). */
#define SERIES_WATCHED                                                                     \
    "NOT EXISTS (SELECT 1 FROM episode e LEFT JOIN watch_state w ON w.key = e.key"         \
    "   WHERE e.series_key = s.key AND e.season > 0 AND e.episode_file_id IS NOT NULL"     \
    "   AND coalesce(w.watched, 0) = 0)"
/* The three computed columns are parameters, so bs_library_series_brief can
 * pass constants and still share read_series and the column numbers. */
#define SERIES_COLUMNS_WITH(watched, season_count, follow)                                 \
    "s.key, s.title, s.year, s.sonarr_id, s.poster_token, s.fanart_token, s.clearlogo_token,"   \
    " " watched ","                                                                        \
    " s.overview, s.rating, s.certification,"                                              \
    " " season_count ","                                                                   \
    " " follow ","                                                                         \
    " s.sort_title"
#define SERIES_COLUMNS                                                                     \
    SERIES_COLUMNS_WITH(SERIES_WATCHED,                                                    \
                        "(SELECT count(DISTINCT e.season) FROM episode e WHERE e.series_key = s.key AND e.season > 0)", \
                        "(SELECT f.follow_state FROM series_state f WHERE f.key = s.key)")
#define SERIES_FROM " FROM series s"

static void read_series(sqlite3_stmt *st, bs_library_series *s)
{
    int64_t sonarr_id = sqlite3_column_int64(st, 3);
    *s = (bs_library_series){
        .key = bs_db_column_dup(st, 0),
        .title = bs_db_column_dup(st, 1),
        .year = sqlite3_column_int(st, 2),
        .sonarr_id = sonarr_id,
        .poster = series_image_handle(sonarr_id, "poster", st, 4),
        .fanart = series_image_handle(sonarr_id, "fanart", st, 5),
        .clearlogo = series_image_handle(sonarr_id, "clearlogo", st, 6),
        .watched = sqlite3_column_int(st, 7) != 0,
        .letter = bs_library_letter_of((const char *)sqlite3_column_text(st, 13)),
    };
    if (!s->poster)
        s->poster = bs_artwork_title_card_handle(s->key, s->title, s->year);
}

static bs_follow_state follow_of(const unsigned char *text)
{
    if (!text)
        return BS_FOLLOW_AUTOMATIC;
    if (strcmp((const char *)text, "following") == 0)
        return BS_FOLLOW_FOLLOWING;
    if (strcmp((const char *)text, "ignored") == 0)
        return BS_FOLLOW_IGNORED;
    return BS_FOLLOW_AUTOMATIC;
}

#define SERIES_AZ "s.sort_title COLLATE NOCASE, s.title COLLATE NOCASE, s.key"

/* A Series' Arrival is that of its newest Episode (with a file). */
#define SERIES_ARRIVAL                                                                     \
    "coalesce((SELECT max(ea.arrival_ms) FROM episode e JOIN episode_arrival ea ON ea.key = e.key" \
    "   WHERE e.series_key = s.key AND e.episode_file_id IS NOT NULL), 0)"

static const char *series_order(bs_grid_sort sort)
{
    switch (sort) {
    case BS_SORT_RECENT:
        return SERIES_ARRIVAL " DESC, " SERIES_AZ;
    case BS_SORT_YEAR:
        return "coalesce(s.year, 0) DESC, " SERIES_AZ;
    case BS_SORT_RATING:
        return "s.rating IS NULL, s.rating DESC, " SERIES_AZ;
    case BS_SORT_AZ:
    default:
        return SERIES_AZ;
    }
}

static bool query_series(sqlite3 *db, const char *where, bs_grid_sort sort, bs_library_series_list *out)
{
    *out = (bs_library_series_list){0};
    sqlite3_stmt *st;
    char *sql = bs_xasprintf("SELECT " SERIES_COLUMNS SERIES_FROM " WHERE %s ORDER BY %s", where, series_order(sort));
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
    free(sql);
    if (rc != SQLITE_OK) {
        BS_LOG_E("library", "Series query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    size_t cap = 0;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (out->count == cap) {
            cap = cap ? cap * 2 : 64;
            out->items = bs_xrealloc(out->items, cap * sizeof *out->items);
        }
        read_series(st, &out->items[out->count++]);
    }
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) {
        BS_LOG_E("library", "Series query failed: %s", sqlite3_errstr(rc));
        bs_library_series_list_clear(out);
        return false;
    }
    return true;
}

bool bs_library_series_az(sqlite3 *db, bs_library_series_list *out)
{
    return query_series(db, SERIES_IN_LIBRARY, BS_SORT_AZ, out);
}

bool bs_library_series_query(sqlite3 *db, bs_grid_prefs prefs, bs_library_series_list *out)
{
    return query_series(db, prefs.unwatched_only ? SERIES_IN_LIBRARY " AND NOT " SERIES_WATCHED : SERIES_IN_LIBRARY,
                        prefs.sort, out);
}

bool bs_catalog_series_az(sqlite3 *db, bs_library_series_list *out) { return query_series(db, "1", BS_SORT_AZ, out); }

/* One Library Series by key, read with `sql` (SERIES_COLUMNS or its brief form). */
static bool series_one(sqlite3 *db, const char *sql, const char *key, bs_library_series *series,
                       bs_library_series_details *details)
{
    *series = (bs_library_series){0};
    *details = (bs_library_series_details){.rating = -1};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Series query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    bs_db_bind_text(st, 1, key);
    bool found = sqlite3_step(st) == SQLITE_ROW;
    if (found) {
        read_series(st, series);
        details->overview = bs_db_column_dup(st, 8);
        details->rating = sqlite3_column_type(st, 9) == SQLITE_NULL ? -1 : sqlite3_column_double(st, 9);
        details->certification = bs_db_column_dup(st, 10);
        details->season_count = sqlite3_column_int(st, 11);
        details->follow = follow_of(sqlite3_column_text(st, 12));
    }
    sqlite3_finalize(st);
    return found;
}

bool bs_library_series_get(sqlite3 *db, const char *key, bs_library_series *series,
                           bs_library_series_details *details)
{
    return series_one(db, "SELECT " SERIES_COLUMNS SERIES_FROM " WHERE s.key = ?1 AND " SERIES_IN_LIBRARY, key,
                      series, details);
}

bool bs_library_series_brief(sqlite3 *db, const char *key, bs_library_series *series,
                             bs_library_series_details *details)
{
    return series_one(db,
                      "SELECT " SERIES_COLUMNS_WITH("0", "0", "NULL") SERIES_FROM " WHERE s.key = ?1 AND "
                          SERIES_IN_LIBRARY,
                      key, series, details);
}

/* ---- Lean Title reads ---------------------------------------------------------- */

void bs_library_titles_clear(bs_library_titles *titles)
{
    for (size_t i = 0; i < titles->count; i++) {
        bs_library_title *t = &titles->items[i];
        free(t->key);
        free(t->title);
        free(t->poster);
        free(t->fanart);
        free(t->clearlogo);
        free(t->sort_title);
        free(t->alternate_titles);
        free(t->original_title);
    }
    free(titles->items);
    *titles = (bs_library_titles){0};
}

/* Columns: key, title, year, source id, poster, fanart and clearlogo tokens,
 * sort_title, alternate_titles, original_title (NULL for a Series). */
static void read_title(sqlite3_stmt *st, bool series, bs_library_title *t)
{
    int64_t id = sqlite3_column_int64(st, 3);
    char *(*handle)(int64_t, const char *, const char *) =
        series ? bs_artwork_sonarr_handle : bs_artwork_radarr_handle;
    const unsigned char *tok[3] = {sqlite3_column_text(st, 4), sqlite3_column_text(st, 5),
                                   sqlite3_column_text(st, 6)};
    *t = (bs_library_title){
        .key = bs_db_column_dup(st, 0),
        .title = bs_db_column_dup(st, 1),
        .year = sqlite3_column_int(st, 2),
        .source_id = id,
        .poster = tok[0] ? handle(id, "poster", (const char *)tok[0]) : NULL,
        .fanart = tok[1] ? handle(id, "fanart", (const char *)tok[1]) : NULL,
        .clearlogo = tok[2] ? handle(id, "clearlogo", (const char *)tok[2]) : NULL,
        .sort_title = bs_db_column_dup(st, 7),
        .alternate_titles = bs_db_column_dup(st, 8),
        .original_title = series ? NULL : bs_db_column_dup(st, 9),
    };
    if (!t->poster)
        t->poster = bs_artwork_title_card_handle(t->key, t->title, t->year);
}

#define TITLE_COLUMNS_MOVIE                                                                \
    "m.key, m.title, m.year, m.radarr_id, m.poster_token, m.fanart_token, m.clearlogo_token,"   \
    " m.sort_title, m.alternate_titles, m.original_title"
#define TITLE_COLUMNS_SERIES                                                               \
    "s.key, s.title, s.year, s.sonarr_id, s.poster_token, s.fanart_token, s.clearlogo_token,"   \
    " s.sort_title, s.alternate_titles, NULL"

static bool read_titles(sqlite3 *db, const char *sql, bool series, const char *after_key, int max,
                        bs_library_titles *out)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Title query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    if (after_key)
        bs_db_bind_text(st, 1, after_key);
    if (max > 0)
        sqlite3_bind_int(st, 2, max);
    size_t cap = 0;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (out->count == cap) {
            cap = cap ? cap * 2 : 64;
            out->items = bs_xrealloc(out->items, cap * sizeof *out->items);
        }
        read_title(st, series, &out->items[out->count++]);
    }
    /* A step error is a failure, not a short last page (Codex R2D4). */
    if (rc != SQLITE_DONE)
        BS_LOG_E("library", "Title query failed: %s", sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return rc == SQLITE_DONE;
}

bool bs_library_titles_page(sqlite3 *db, bs_subject_kind kind, bool library_only, const char *after_key,
                            int max, bs_library_titles *out)
{
    *out = (bs_library_titles){0};
    bool series = kind == BS_SUBJECT_SERIES;
    /* The unary + on has_file keeps SQLite on the primary key's range scan;
     * without it the movie_library index is chosen and every page sorts every
     * Movie. */
    const char *sql = series ? (library_only ? "SELECT " TITLE_COLUMNS_SERIES " FROM series s WHERE s.key > ?1 AND "
                                               SERIES_IN_LIBRARY " ORDER BY s.key LIMIT ?2"
                                             : "SELECT " TITLE_COLUMNS_SERIES
                                               " FROM series s WHERE s.key > ?1 ORDER BY s.key LIMIT ?2")
                             : (library_only ? "SELECT " TITLE_COLUMNS_MOVIE " FROM movie m WHERE m.key > ?1 AND +m."
                                               MOVIE_IN_LIBRARY " ORDER BY m.key LIMIT ?2"
                                             : "SELECT " TITLE_COLUMNS_MOVIE
                                               " FROM movie m WHERE m.key > ?1 ORDER BY m.key LIMIT ?2");
    bool ok = read_titles(db, sql, series, after_key ? after_key : "", max, out);
    if (!ok)
        bs_library_titles_clear(out);
    return ok;
}

bool bs_library_titles_az(sqlite3 *db, bs_subject_kind kind, bool library_only, bs_library_titles *out)
{
    *out = (bs_library_titles){0};
    bool series = kind == BS_SUBJECT_SERIES;
    const char *sql = series ? (library_only ? "SELECT " TITLE_COLUMNS_SERIES " FROM series s WHERE "
                                               SERIES_IN_LIBRARY " ORDER BY " SERIES_AZ
                                             : "SELECT " TITLE_COLUMNS_SERIES " FROM series s ORDER BY " SERIES_AZ)
                             : (library_only ? "SELECT " TITLE_COLUMNS_MOVIE " FROM movie m WHERE m." MOVIE_IN_LIBRARY
                                               " ORDER BY " MOVIE_AZ
                                             : "SELECT " TITLE_COLUMNS_MOVIE " FROM movie m ORDER BY " MOVIE_AZ);
    bool ok = read_titles(db, sql, series, NULL, 0, out);
    if (!ok)
        bs_library_titles_clear(out);
    return ok;
}

/* An Episode's status at wall time `now_ms`, from its file and air time. */
static bs_episode_status episode_status(const bs_library_episode *e, int64_t now_ms)
{
    return e->file_id                               ? BS_EPISODE_PLAYABLE
           : e->air_ms >= 0 && e->air_ms <= now_ms ? BS_EPISODE_MISSING
                                                    : BS_EPISODE_UNAIRED;
}

bool bs_library_series_episodes(sqlite3 *db, const char *series_key, int64_t now_ms, bs_library_episodes *out)
{
    *out = (bs_library_episodes){0};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db,
                           "SELECT e.key, e.season, e.number, e.title, e.air_date, e.air_ms, e.runtime_min,"
                           " e.episode_file_id, w.watched, w.resume_ms, w.duration_ms"
                           " FROM episode e LEFT JOIN watch_state w ON w.key = e.key"
                           " WHERE e.series_key = ?1 ORDER BY e.season, e.number, e.key",
                           -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Episodes query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    bs_db_bind_text(st, 1, series_key);
    size_t cap = 0;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (out->count == cap) {
            cap = cap ? cap * 2 : 32;
            out->items = bs_xrealloc(out->items, cap * sizeof *out->items);
        }
        bs_library_episode *e = &out->items[out->count++];
        *e = (bs_library_episode){
            .key = bs_db_column_dup(st, 0),
            .season = sqlite3_column_int(st, 1),
            .number = sqlite3_column_int(st, 2),
            .title = bs_db_column_dup(st, 3),
            .air_date = bs_db_column_dup(st, 4),
            .air_ms = sqlite3_column_type(st, 5) == SQLITE_NULL ? -1 : sqlite3_column_int64(st, 5),
            .runtime_min = sqlite3_column_int(st, 6),
            .file_id = column_int_or_zero(st, 7),
            .watch = {
                .watched = sqlite3_column_int(st, 8) != 0,
                .resume_ms = column_int_or_zero(st, 9),
                .duration_ms = column_int_or_zero(st, 10),
            },
        };
        e->status = episode_status(e, now_ms);
    }
    sqlite3_finalize(st);
    /* A partial list would make a bulk mark mark only some Episodes. */
    if (rc != SQLITE_DONE) {
        BS_LOG_E("library", "Episodes query failed: %s", sqlite3_errstr(rc));
        bs_library_episodes_clear(out);
        return false;
    }
    return true;
}

int64_t bs_library_episodes_next_status_change(const bs_library_episodes *episodes, int64_t now_ms)
{
    int64_t next = -1;
    for (size_t i = 0; i < episodes->count; i++) {
        const bs_library_episode *e = &episodes->items[i];
        /* episode_status: no file and an air time still ahead is Unaired until then. */
        if (!e->file_id && e->air_ms > now_ms && (next < 0 || e->air_ms < next))
            next = e->air_ms;
    }
    return next;
}

int bs_next_up_index(const bs_library_episode *eps, size_t count)
{
    /* The furthest-along Watched regular Episode; the list is in order. */
    int furthest = -1;
    for (size_t i = 0; i < count; i++)
        if (eps[i].season > 0 && eps[i].watch.watched)
            furthest = (int)i;
    for (size_t i = furthest < 0 ? 0 : (size_t)furthest + 1; i < count; i++)
        if (eps[i].season > 0)
            return (int)i;
    return -1;
}

void bs_library_episode_file_keys(sqlite3 *db, const char *key, bs_ptr_list *out)
{
    *out = (bs_ptr_list){0};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db,
                           "SELECT o.key FROM episode e JOIN episode o"
                           " ON o.series_key = e.series_key AND o.episode_file_id = e.episode_file_id"
                           " WHERE e.key = ?1 ORDER BY o.season, o.number, o.key",
                           -1, &st, NULL) == SQLITE_OK) {
        bs_db_bind_text(st, 1, key);
        int rc;
        while ((rc = sqlite3_step(st)) == SQLITE_ROW)
            bs_ptr_list_push(out, bs_db_column_dup(st, 0));
        sqlite3_finalize(st);
        /* Some of the file's Episodes and not others would be marked
         * apart: on a failed read, only the one asked for. */
        if (rc != SQLITE_DONE) {
            BS_LOG_E("library", "Episodes sharing %s's file: %s", key, sqlite3_errstr(rc));
            bs_ptr_list_clear(out, free);
        }
    }
    if (!out->count)
        bs_ptr_list_push(out, bs_xstrdup(key));
}

char *bs_library_series_key_of(const char *episode_key)
{
    /* "tvdb:<series>:..." -> "tvdb:<series>" */
    const char *first = episode_key ? strchr(episode_key, ':') : NULL;
    const char *second = first ? strchr(first + 1, ':') : NULL;
    return second ? bs_xstrndup(episode_key, (size_t)(second - episode_key)) : NULL;
}

static bool episode_known(sqlite3 *db, const char *key)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM episode WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return true; /* unknown: leave the key as it is */
    bs_db_bind_text(st, 1, key);
    bool known = sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return known;
}

char *bs_library_episode_key_now(sqlite3 *db, const char *key)
{
    char *series = bs_library_series_key_of(key);
    if (!series)
        return NULL;
    /* The fallback key's tail, as sonarr_series.c makes it: ":s01e02". */
    const char *tail = key + strlen(series);
    int season = -1, number = -1, used = 0;
    char *now = NULL;
    if (sscanf(tail, ":s%de%d%n", &season, &number, &used) == 2 && tail[used] == '\0' && season >= 0 &&
        number >= 0 && !episode_known(db, key)) {
        sqlite3_stmt *st;
        if (sqlite3_prepare_v2(db, "SELECT key FROM episode WHERE series_key = ?1 AND season = ?2 AND number = ?3",
                               -1, &st, NULL) == SQLITE_OK) {
            bs_db_bind_text(st, 1, series);
            sqlite3_bind_int(st, 2, season);
            sqlite3_bind_int(st, 3, number);
            if (sqlite3_step(st) == SQLITE_ROW)
                now = bs_db_column_dup(st, 0);
            sqlite3_finalize(st);
        }
    }
    free(series);
    if (now && strcmp(now, key) == 0) {
        free(now);
        now = NULL;
    }
    return now;
}

bs_follow_state bs_library_follow_state(sqlite3 *db, const char *series_key)
{
    bs_follow_state follow = BS_FOLLOW_AUTOMATIC;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT follow_state FROM series_state WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return follow;
    bs_db_bind_text(st, 1, series_key);
    if (sqlite3_step(st) == SQLITE_ROW)
        follow = follow_of(sqlite3_column_text(st, 0));
    sqlite3_finalize(st);
    return follow;
}

/* ---- What Home's rules read ---------------------------------------------------- */

/* The same WHERE and ORDER BY as bs_library_movies_az, so each Movie has the
 * same index (Home's rules break ties on it). A Movie key only meets a
 * watch_state and a movie_arrival row. */
static const char activity_movies_sql[] =
    "SELECT m.key, w.watched, w.resume_ms, w.duration_ms, w.last_played_ms, w.watched_at_ms, a.arrival_ms"
    " FROM movie m"
    " LEFT JOIN watch_state w ON w.key = m.key"
    " LEFT JOIN movie_arrival a ON a.key = m.key"
    " WHERE m." MOVIE_IN_LIBRARY " ORDER BY " MOVIE_AZ;

/* The same membership and order as bs_library_series_az. */
static const char activity_series_sql[] =
    "SELECT s.key, f.follow_state, f.last_activity_ms"
    " FROM series s LEFT JOIN series_state f ON f.key = s.key"
    " WHERE " SERIES_IN_LIBRARY " ORDER BY " SERIES_AZ;

/* Every Episode, in the episode_list index's own order (no sort, no join to
 * series): within a Series by (season, number, key), as
 * bs_library_series_episodes orders them. An Episode key only meets a
 * watch_state and an episode_arrival row. */
static const char activity_episodes_sql[] =
    "SELECT e.series_key, e.key, e.season, e.number, e.title, e.air_ms, e.runtime_min, e.episode_file_id,"
    " w.watched, w.resume_ms, w.duration_ms, w.last_played_ms, w.watched_at_ms, a.arrival_ms"
    " FROM episode e"
    " LEFT JOIN watch_state w ON w.key = e.key"
    " LEFT JOIN episode_arrival a ON a.key = e.key"
    " ORDER BY e.series_key, e.season, e.number, e.key";

static int64_t column_or(sqlite3_stmt *st, int col, int64_t fallback)
{
    return sqlite3_column_type(st, col) == SQLITE_NULL ? fallback : sqlite3_column_int64(st, col);
}

/* Prepares `sql`; NULL (logged) on failure. */
static sqlite3_stmt *activity_prepare(sqlite3 *db, const char *sql, const char *what)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Home %s query failed: %s", what, sqlite3_errmsg(db));
        return NULL;
    }
    return st;
}

/* Finalizes a statement stepped until it stopped returning rows; false
 * (logged) unless it ran to the end. */
static bool activity_done(sqlite3 *db, sqlite3_stmt *st, int rc, const char *what)
{
    bool ok = rc == SQLITE_DONE;
    if (!ok)
        BS_LOG_E("library", "Home %s query failed: %s", what, sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return ok;
}

static bool activity_movies(sqlite3 *db, bs_library_activity *out)
{
    sqlite3_stmt *st = activity_prepare(db, activity_movies_sql, "Movies");
    if (!st)
        return false;
    size_t cap = 0;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (out->movie_count == cap) {
            cap = cap ? cap * 2 : 64;
            out->movies = bs_xrealloc(out->movies, cap * sizeof *out->movies);
        }
        out->movies[out->movie_count++] = (bs_library_movie_activity){
            .key = bs_db_column_dup(st, 0),
            .watch = {sqlite3_column_int(st, 1) != 0, column_or(st, 2, 0), column_or(st, 3, 0)},
            .times = {column_or(st, 4, 0), column_or(st, 5, 0), column_or(st, 6, -1)},
        };
    }
    return activity_done(db, st, rc, "Movies");
}

static bool activity_series(sqlite3 *db, bs_library_activity *out)
{
    sqlite3_stmt *st = activity_prepare(db, activity_series_sql, "Series");
    if (!st)
        return false;
    size_t cap = 0;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (out->series_count == cap) {
            cap = cap ? cap * 2 : 64;
            out->series = bs_xrealloc(out->series, cap * sizeof *out->series);
        }
        out->series[out->series_count++] = (bs_library_series_activity){
            .key = bs_db_column_dup(st, 0),
            .follow = follow_of(sqlite3_column_text(st, 1)),
            .last_activity_ms = column_or(st, 2, 0),
        };
    }
    return activity_done(db, st, rc, "Series");
}

static int compare_series_activity(const void *a, const void *b)
{
    return strcmp((*(bs_library_series_activity *const *)a)->key, (*(bs_library_series_activity *const *)b)->key);
}

static int compare_key_series_activity(const void *key, const void *elem)
{
    return strcmp(key, (*(bs_library_series_activity *const *)elem)->key);
}

/* Reads every Episode once and hands each run of one Series' rows to that
 * Series (looked up by key); a Series outside the Library is skipped. */
static bool activity_episodes(sqlite3 *db, int64_t now_ms, bs_library_activity *out)
{
    sqlite3_stmt *st = activity_prepare(db, activity_episodes_sql, "Episodes");
    if (!st)
        return false;
    bs_library_series_activity **by_key = bs_xcalloc(out->series_count + 1, sizeof *by_key);
    for (size_t i = 0; i < out->series_count; i++)
        by_key[i] = &out->series[i];
    qsort(by_key, out->series_count, sizeof *by_key, compare_series_activity);
    size_t *caps = bs_xcalloc(out->series_count + 1, sizeof *caps);
    bs_library_series_activity *cur = NULL;
    char *cur_key = NULL;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *series_key = (const char *)sqlite3_column_text(st, 0);
        if (!series_key)
            continue;
        if (!cur_key || strcmp(cur_key, series_key) != 0) {
            free(cur_key);
            cur_key = bs_xstrdup(series_key);
            bs_library_series_activity **found =
                out->series_count ? bsearch(series_key, by_key, out->series_count, sizeof *by_key,
                                            compare_key_series_activity)
                                  : NULL;
            cur = found ? *found : NULL;
        }
        if (!cur)
            continue;
        size_t *cap = &caps[cur - out->series];
        bs_library_episodes *eps = &cur->episodes;
        if (eps->count == *cap) {
            *cap = *cap ? *cap * 2 : 32;
            eps->items = bs_xrealloc(eps->items, *cap * sizeof *eps->items);
            cur->times = bs_xrealloc(cur->times, *cap * sizeof *cur->times);
        }
        bs_library_episode *e = &eps->items[eps->count];
        *e = (bs_library_episode){
            .key = bs_db_column_dup(st, 1),
            .season = sqlite3_column_int(st, 2),
            .number = sqlite3_column_int(st, 3),
            .title = bs_db_column_dup(st, 4),
            .air_ms = column_or(st, 5, -1),
            .runtime_min = sqlite3_column_int(st, 6),
            .file_id = column_or(st, 7, 0),
            .watch = {sqlite3_column_int(st, 8) != 0, column_or(st, 9, 0), column_or(st, 10, 0)},
        };
        e->status = episode_status(e, now_ms);
        cur->times[eps->count++] = (bs_library_times){column_or(st, 11, 0), column_or(st, 12, 0), column_or(st, 13, -1)};
    }
    free(cur_key);
    free(caps);
    free(by_key);
    return activity_done(db, st, rc, "Episodes");
}

bool bs_library_activity_load(sqlite3 *db, int64_t now_ms, bs_library_activity *out)
{
    *out = (bs_library_activity){0};
    bool ok = activity_movies(db, out) && activity_series(db, out) && activity_episodes(db, now_ms, out);
    if (!ok)
        bs_library_activity_clear(out);
    return ok;
}

void bs_library_activity_clear(bs_library_activity *activity)
{
    for (size_t i = 0; i < activity->movie_count; i++)
        free(activity->movies[i].key);
    for (size_t i = 0; i < activity->series_count; i++) {
        free(activity->series[i].key);
        free(activity->series[i].times);
        bs_library_episodes_clear(&activity->series[i].episodes);
    }
    free(activity->movies);
    free(activity->series);
    *activity = (bs_library_activity){0};
}

bool bs_library_movie_file(sqlite3 *db, const char *key, char **path, char **title)
{
    *path = *title = NULL;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
                           "SELECT file_path, title FROM movie WHERE key = ?1 AND " MOVIE_IN_LIBRARY
                           " AND file_path IS NOT NULL",
                           -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Movie file query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    bs_db_bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW) {
        *path = bs_db_column_dup(st, 0);
        *title = bs_db_column_dup(st, 1);
    }
    sqlite3_finalize(st);
    return *path != NULL;
}

char *bs_library_episode_heading(sqlite3 *db, const char *key)
{
    sqlite3_stmt *st = NULL;
    char *out = NULL;
    if (sqlite3_prepare_v2(db, "SELECT season, number, title FROM episode WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return NULL;
    bs_db_bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *title = sqlite3_column_text(st, 2);
        if (title && *title)
            out = bs_xasprintf("S%d·E%d · %s", sqlite3_column_int(st, 0), sqlite3_column_int(st, 1),
                               (const char *)title);
        else
            out = bs_xasprintf("S%d·E%d", sqlite3_column_int(st, 0), sqlite3_column_int(st, 1));
    }
    sqlite3_finalize(st);
    return out;
}

/* Every Episode-to-file join also matches the Series: a file id is
 * Sonarr's own and unique, but a file row that somehow belongs to another
 * Series must never give an Episode that Series' path. */
double bs_library_file_fps(sqlite3 *db, bool episode, const char *key)
{
    const char *sql = episode ? "SELECT json_extract(f.raw_json, '$.mediaInfo.videoFps') FROM episode e"
                                " JOIN episode_file f ON f.sonarr_id = e.episode_file_id"
                                " AND f.series_key = e.series_key WHERE e.key = ?1"
                              : "SELECT json_extract(raw_json, '$.movieFile.mediaInfo.videoFps') FROM movie"
                                " WHERE key = ?1";
    sqlite3_stmt *st = NULL;
    double fps = 0;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_D("library", "frame rate query failed: %s", sqlite3_errmsg(db));
        return 0;
    }
    bs_db_bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL)
        fps = sqlite3_column_double(st, 0);
    sqlite3_finalize(st);
    return fps > 0 && fps < 1000 ? fps : 0;
}

int bs_library_dynamic_range_hdr(const char *type)
{
    if (!type)
        return -1;
    if (!type[0] || strcmp(type, "DV SDR") == 0)
        return 0;
    if (strcmp(type, "DV") == 0)
        return -1;
    return 1;
}

int bs_library_file_hdr(sqlite3 *db, bool episode, const char *key)
{
    const char *sql = episode ? "SELECT json_extract(f.raw_json, '$.mediaInfo.videoDynamicRangeType') FROM episode e"
                                " JOIN episode_file f ON f.sonarr_id = e.episode_file_id"
                                " AND f.series_key = e.series_key WHERE e.key = ?1"
                              : "SELECT json_extract(raw_json, '$.movieFile.mediaInfo.videoDynamicRangeType')"
                                " FROM movie WHERE key = ?1";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_D("library", "dynamic range query failed: %s", sqlite3_errmsg(db));
        return -1;
    }
    bs_db_bind_text(st, 1, key);
    int hdr = -1;
    if (sqlite3_step(st) == SQLITE_ROW)
        hdr = bs_library_dynamic_range_hdr((const char *)sqlite3_column_text(st, 0));
    sqlite3_finalize(st);
    return hdr;
}

/* ---- Media Facts -------------------------------------------------------------- */

/* The columns read_media reads, from the raw JSON `J` with the file at
 * path `P` ("$.movieFile" in a Movie's, "$" in an Episode file's). */
#define MEDIA_COLUMNS(J, P)                                                                                         \
    "json_type(" J ", '" P ".mediaInfo'), json_extract(" J ", '" P ".mediaInfo.resolution'),"                     \
    " json_extract(" J ", '" P ".mediaInfo.videoDynamicRangeType'), json_extract(" J ", '" P ".mediaInfo.videoCodec'),"  \
    " json_extract(" J ", '" P ".mediaInfo.videoBitDepth'), json_extract(" J ", '" P ".mediaInfo.audioCodec'),"   \
    " json_extract(" J ", '" P ".mediaInfo.audioChannels'), json_extract(" J ", '" P ".mediaInfo.audioStreamCount'),"   \
    " json_extract(" J ", '" P ".mediaInfo.subtitles'), json_extract(" J ", '" P ".mediaInfo.runTime'),"          \
    " json_extract(" J ", '" P ".size')"

static char *column_text_dup(sqlite3_stmt *st, int col)
{
    return sqlite3_column_type(st, col) == SQLITE_TEXT ? bs_db_column_dup(st, col) : NULL;
}

static void read_media(sqlite3_stmt *st, int col, bs_media_facts *f)
{
    *f = (bs_media_facts){0};
    int64_t size = column_int_or_zero(st, col + 10);
    f->size = size > 0 ? size : 0;
    if (sqlite3_column_type(st, col) != SQLITE_TEXT ||
        strcmp((const char *)sqlite3_column_text(st, col), "object") != 0)
        return;
    f->measured = true;
    bs_media_parse_resolution((const char *)sqlite3_column_text(st, col + 1), &f->width, &f->height);
    f->range = column_text_dup(st, col + 2);
    f->video_codec = column_text_dup(st, col + 3);
    f->bit_depth = (int)column_int_or_zero(st, col + 4);
    f->audio_codec = column_text_dup(st, col + 5);
    f->channels = sqlite3_column_type(st, col + 6) == SQLITE_NULL ? 0 : sqlite3_column_double(st, col + 6);
    f->audio_tracks = (int)column_int_or_zero(st, col + 7);
    f->subtitle_tracks = bs_media_count_list((const char *)sqlite3_column_text(st, col + 8));
    f->runtime_s = bs_media_parse_runtime((const char *)sqlite3_column_text(st, col + 9));
}

bool bs_library_movie_media(sqlite3 *db, const char *key, bs_media_facts *out)
{
    *out = (bs_media_facts){0};
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
                           "SELECT " MEDIA_COLUMNS("raw_json", "$.movieFile")
                           " FROM movie WHERE key = ?1 AND json_type(raw_json, '$.movieFile') = 'object'",
                           -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_D("library", "media facts query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    bs_db_bind_text(st, 1, key);
    bool found = sqlite3_step(st) == SQLITE_ROW;
    if (found)
        read_media(st, 0, out);
    sqlite3_finalize(st);
    return found;
}

void bs_library_episode_extras_free(bs_library_episode_extra *extras, size_t count)
{
    if (!extras)
        return;
    for (size_t i = 0; i < count; i++) {
        free(extras[i].overview);
        bs_media_facts_clear(&extras[i].media);
    }
    free(extras);
}

void bs_library_series_episode_extras(sqlite3 *db, const char *series_key, const bs_library_episodes *eps,
                                      bs_library_episode_extra **out)
{
    *out = NULL;
    sqlite3_stmt *st = NULL;
    /* The order bs_library_series_episodes lists them in. */
    if (sqlite3_prepare_v2(db,
                           "SELECT e.key, e.overview, " MEDIA_COLUMNS("f.raw_json", "$")
                           " FROM episode e LEFT JOIN episode_file f"
                           " ON f.sonarr_id = e.episode_file_id AND f.series_key = e.series_key"
                           " WHERE e.series_key = ?1 ORDER BY e.season, e.number, e.key",
                           -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_D("library", "Episode extras query failed: %s", sqlite3_errmsg(db));
        return;
    }
    bs_db_bind_text(st, 1, series_key);
    bs_library_episode_extra *extras = eps->count ? bs_xcalloc(eps->count, sizeof *extras) : NULL;
    size_t n = 0;
    bool same = true;
    while (same && sqlite3_step(st) == SQLITE_ROW) {
        const char *key = (const char *)sqlite3_column_text(st, 0);
        if (n >= eps->count || !key || strcmp(key, eps->items[n].key) != 0) {
            same = false;
            break;
        }
        extras[n].overview = column_text_dup(st, 1);
        if (extras[n].overview && !extras[n].overview[0]) {
            free(extras[n].overview);
            extras[n].overview = NULL;
        }
        if (eps->items[n].file_id)
            read_media(st, 2, &extras[n].media);
        n++;
    }
    sqlite3_finalize(st);
    if (!same || n != eps->count) {
        bs_library_episode_extras_free(extras, eps->count);
        return;
    }
    *out = extras;
}

/* ---- Episode playback (ticket 14) ------------------------------------------ */

bool bs_library_episode_file(sqlite3 *db, const char *key, char **path)
{
    *path = NULL;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
                           "SELECT f.path FROM episode e JOIN episode_file f"
                           " ON f.sonarr_id = e.episode_file_id AND f.series_key = e.series_key"
                           " WHERE e.key = ?1 AND f.path IS NOT NULL",
                           -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Episode file query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    bs_db_bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW)
        *path = bs_db_column_dup(st, 0);
    sqlite3_finalize(st);
    return *path != NULL;
}
