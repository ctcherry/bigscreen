#include "core/library.h"

#include <stdlib.h>

#include "core/log.h"
#include "core/store/db.h"
#include "core/util.h"

/* The one place Library membership is decided for Movies. */
#define MOVIE_IN_LIBRARY "has_file = 1"

void bs_library_movies_clear(bs_library_movies *movies)
{
    for (size_t i = 0; i < movies->count; i++) {
        bs_library_movie *m = &movies->items[i];
        free(m->key);
        free(m->title);
        free(m->poster);
        free(m->fanart);
        free(m->clearlogo);
    }
    free(movies->items);
    *movies = (bs_library_movies){0};
}

/* An image handle for the Artwork Pipeline: which source and record to
 * fetch from, the role, and the token that changes with the image. Opaque
 * to everything else. */
static char *movie_image_handle(int64_t radarr_id, const char *role, sqlite3_stmt *st, int col)
{
    const unsigned char *token = sqlite3_column_text(st, col);
    if (!token)
        return NULL;
    return bs_xasprintf("radarr:%lld:%s:%s", (long long)radarr_id, role, (const char *)token);
}

bool bs_library_movies_az(sqlite3 *db, bs_library_movies *out)
{
    *out = (bs_library_movies){0};
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db,
                           "SELECT key, title, year, radarr_id, poster_token, fanart_token, clearlogo_token"
                           " FROM movie WHERE " MOVIE_IN_LIBRARY
                           " ORDER BY sort_title COLLATE NOCASE, title COLLATE NOCASE, key",
                           -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Movies query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    size_t cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (out->count == cap) {
            cap = cap ? cap * 2 : 64;
            out->items = bs_xrealloc(out->items, cap * sizeof *out->items);
        }
        int64_t radarr_id = sqlite3_column_int64(st, 3);
        out->items[out->count++] = (bs_library_movie){
            .key = bs_db_column_dup(st, 0),
            .title = bs_db_column_dup(st, 1),
            .year = sqlite3_column_int(st, 2),
            .poster = movie_image_handle(radarr_id, "poster", st, 4),
            .fanart = movie_image_handle(radarr_id, "fanart", st, 5),
            .clearlogo = movie_image_handle(radarr_id, "clearlogo", st, 6),
        };
    }
    sqlite3_finalize(st);
    return true;
}
