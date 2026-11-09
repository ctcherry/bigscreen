#include "core/store/catalog.h"

#include <stdlib.h>
#include <string.h>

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

static bool delete_removed(sqlite3 *db, const bs_movie_list *movies, bs_ptr_list *changed, char **error)
{
    const char **keys = bs_xcalloc(movies->count, sizeof *keys);
    for (size_t i = 0; i < movies->count; i++)
        keys[i] = movies->items[i].key;
    qsort(keys, movies->count, sizeof *keys, compare_keys);

    bs_ptr_list removed = {0};
    sqlite3_stmt *st;
    bool ok = sqlite3_prepare_v2(db, "SELECT key FROM movie", -1, &st, NULL) == SQLITE_OK;
    while (ok && sqlite3_step(st) == SQLITE_ROW) {
        const char *key = (const char *)sqlite3_column_text(st, 0);
        if (!bsearch(&key, keys, movies->count, sizeof *keys, compare_keys))
            bs_ptr_list_push(&removed, bs_xstrdup(key));
    }
    sqlite3_finalize(st);
    free(keys);
    if (!ok) {
        bs_ptr_list_clear(&removed, free);
        return fail(db, error, "reading movies");
    }

    ok = sqlite3_prepare_v2(db, "DELETE FROM movie WHERE key = ?1", -1, &st, NULL) == SQLITE_OK;
    for (size_t i = 0; ok && i < removed.count; i++) {
        bs_db_bind_text(st, 1, removed.items[i]);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_reset(st);
    }
    sqlite3_finalize(st);
    if (!ok) {
        bs_ptr_list_clear(&removed, free);
        return fail(db, error, "removing movies");
    }
    for (size_t i = 0; i < removed.count; i++)
        bs_ptr_list_push(changed, removed.items[i]);
    bs_ptr_list_clear(&removed, NULL);
    return true;
}

bool bs_catalog_replace_movies(sqlite3 *db, const bs_movie_list *movies, bs_ptr_list *changed, char **error)
{
    *error = NULL;
    if (!delete_removed(db, movies, changed, error))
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
