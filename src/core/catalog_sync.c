#include "core/catalog_sync.h"

#include <stdlib.h>

#include "core/log.h"
#include "core/sources/radarr.h"
#include "core/store/catalog.h"
#include "core/store/db.h"
#include "core/store/state.h"

void bs_sync_result_clear(bs_sync_result *result)
{
    free(result->error);
    bs_ptr_list_clear(&result->changed, free);
    *result = (bs_sync_result){0};
}

char *bs_sync_radarr_light_url(const bs_source_config *radarr)
{
    bs_source_client client = bs_radarr_client(NULL, radarr);
    return bs_radarr_movies_url(&client);
}

void bs_sync_radarr_light_apply(sqlite3 *db, const bs_source_config *radarr, bs_http_response *response,
                                int64_t now_ms, bs_sync_result *out)
{
    *out = (bs_sync_result){0};
    bs_movie_list movies = {0};
    bs_source_client client = bs_radarr_client(NULL, radarr);
    bs_source_reply reply;
    bool fetched = bs_radarr_movies_from_response(&client, response, &movies, &reply);
    if (!fetched)
        out->error = bs_xstrdup(reply.message ? reply.message : "Radarr's Movies couldn't be fetched");
    bs_source_reply_clear(&reply);
    if (!fetched)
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
    if (!out->ok)
        BS_LOG_W("sync", "Radarr sync failed; keeping the last good catalog: %s", out->error);
}
