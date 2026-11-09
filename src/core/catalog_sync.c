#include "core/catalog_sync.h"

#include <stdlib.h>

#include "core/log.h"
#include "core/sources/radarr_movie.h"
#include "core/store/catalog.h"
#include "core/store/db.h"
#include "core/store/state.h"

void bs_sync_result_clear(bs_sync_result *result)
{
    free(result->error);
    bs_ptr_list_clear(&result->changed, free);
    *result = (bs_sync_result){0};
}

void bs_sync_radarr_light(sqlite3 *db, const bs_http_port *http, const bs_source_config *radarr, int64_t now_ms,
                          bs_sync_result *out)
{
    *out = (bs_sync_result){0};
    bs_movie_list movies;
    if (!bs_radarr_fetch_movies(http, radarr, &movies, &out->error))
        goto done;
    out->title_count = movies.count;
    /* One transaction over catalog.db and the attached state.db. In WAL mode
     * the commit is atomic per file only; ADR 0009 says why that's safe. */
    if (!bs_db_begin(db, &out->error))
        goto done;
    if (!bs_catalog_replace_movies(db, &movies, &out->changed, &out->error) ||
        !bs_state_record_movie_sightings(db, &movies, now_ms, &out->error) || !bs_db_commit(db, &out->error)) {
        bs_db_rollback(db);
        bs_ptr_list_clear(&out->changed, free);
        goto done;
    }
    out->ok = true;
done:
    bs_movie_list_clear(&movies);
    if (out->ok)
        BS_LOG_I("sync", "Radarr: %zu Movies, %zu changed", out->title_count, out->changed.count);
    else
        BS_LOG_W("sync", "Radarr sync failed; keeping the last good catalog: %s", out->error);
}
