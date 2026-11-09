#include "core/library.h"

#include <stdlib.h>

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
