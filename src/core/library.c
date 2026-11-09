#include "core/library.h"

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
    " m.overview, m.rating, m.certification"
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
    };
    /* No poster: a generated title card stands in for it. */
    if (!m->poster)
        m->poster = bs_artwork_title_card_handle(m->key, m->title, m->year);
}

static bool query_movies(sqlite3 *db, const char *where, bs_library_movies *out)
{
    *out = (bs_library_movies){0};
    sqlite3_stmt *st;
    char *sql = bs_xasprintf("SELECT " MOVIE_COLUMNS MOVIE_FROM " WHERE %s"
                             " ORDER BY m.sort_title COLLATE NOCASE, m.title COLLATE NOCASE, m.key",
                             where);
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
    free(sql);
    if (rc != SQLITE_OK) {
        BS_LOG_E("library", "Movies query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    size_t cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (out->count == cap) {
            cap = cap ? cap * 2 : 64;
            out->items = bs_xrealloc(out->items, cap * sizeof *out->items);
        }
        read_movie(st, &out->items[out->count++]);
    }
    sqlite3_finalize(st);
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

bool bs_library_movies_az(sqlite3 *db, bs_library_movies *out) { return query_movies(db, "m." MOVIE_IN_LIBRARY, out); }

bool bs_catalog_movies_az(sqlite3 *db, bs_library_movies *out) { return query_movies(db, "1", out); }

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
#define SERIES_COLUMNS                                                                     \
    "s.key, s.title, s.year, s.sonarr_id, s.poster_token, s.fanart_token, s.clearlogo_token,"   \
    " NOT EXISTS (SELECT 1 FROM episode e LEFT JOIN watch_state w ON w.key = e.key"         \
    "   WHERE e.series_key = s.key AND e.season > 0 AND e.episode_file_id IS NOT NULL"     \
    "   AND coalesce(w.watched, 0) = 0),"                                                  \
    " s.overview, s.rating, s.certification,"                                              \
    " (SELECT count(DISTINCT e.season) FROM episode e WHERE e.series_key = s.key AND e.season > 0)," \
    " (SELECT f.follow_state FROM series_state f WHERE f.key = s.key)"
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

static bool query_series(sqlite3 *db, const char *where, bs_library_series_list *out)
{
    *out = (bs_library_series_list){0};
    sqlite3_stmt *st;
    char *sql = bs_xasprintf("SELECT " SERIES_COLUMNS SERIES_FROM " WHERE %s"
                             " ORDER BY s.sort_title COLLATE NOCASE, s.title COLLATE NOCASE, s.key",
                             where);
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
    free(sql);
    if (rc != SQLITE_OK) {
        BS_LOG_E("library", "Series query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    size_t cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (out->count == cap) {
            cap = cap ? cap * 2 : 64;
            out->items = bs_xrealloc(out->items, cap * sizeof *out->items);
        }
        read_series(st, &out->items[out->count++]);
    }
    sqlite3_finalize(st);
    return true;
}

bool bs_library_series_az(sqlite3 *db, bs_library_series_list *out) { return query_series(db, SERIES_IN_LIBRARY, out); }

bool bs_catalog_series_az(sqlite3 *db, bs_library_series_list *out) { return query_series(db, "1", out); }

bool bs_library_series_get(sqlite3 *db, const char *key, bs_library_series *series,
                           bs_library_series_details *details)
{
    *series = (bs_library_series){0};
    *details = (bs_library_series_details){.rating = -1};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT " SERIES_COLUMNS SERIES_FROM " WHERE s.key = ?1 AND " SERIES_IN_LIBRARY, -1,
                           &st, NULL) != SQLITE_OK) {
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
    while (sqlite3_step(st) == SQLITE_ROW) {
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
        e->status = e->file_id         ? BS_EPISODE_PLAYABLE
                    : e->air_ms >= 0 && e->air_ms <= now_ms ? BS_EPISODE_MISSING
                                                            : BS_EPISODE_UNAIRED;
    }
    sqlite3_finalize(st);
    return true;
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
        while (sqlite3_step(st) == SQLITE_ROW)
            bs_ptr_list_push(out, bs_db_column_dup(st, 0));
        sqlite3_finalize(st);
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
