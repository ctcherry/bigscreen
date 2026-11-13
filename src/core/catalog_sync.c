#include "core/catalog_sync.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/sources/radarr.h"
#include "core/sources/sonarr.h"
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

/* ---- Sonarr --------------------------------------------------------------- */

/* One Series whose Episodes are being fetched. */
typedef struct wanted_series {
    size_t series; /* index into bs_sonarr_sync.series */
    bool answered;
    bool ok;
    bs_episode_list episodes;
} wanted_series;

struct bs_sonarr_sync {
    bs_source_client client;
    bs_series_list series;
    wanted_series *wanted;
    size_t wanted_count;
};

char *bs_sync_sonarr_series_url(const bs_source_config *sonarr)
{
    bs_source_client client = bs_sonarr_client(NULL, sonarr);
    return bs_sonarr_series_url(&client);
}

bs_sonarr_sync *bs_sync_sonarr_series_apply(sqlite3 *db, const bs_source_config *sonarr, bs_http_response *response,
                                            bool full, char **error)
{
    if (error)
        *error = NULL;
    bs_sonarr_sync *sync = bs_xcalloc(1, sizeof *sync);
    sync->client = bs_sonarr_client(NULL, sonarr);
    bs_source_reply reply;
    bool fetched = bs_sonarr_series_from_response(&sync->client, response, &sync->series, &reply);
    if (!fetched) {
        BS_LOG_W("sync", "Sonarr sync failed; keeping the last good catalog: %s",
                 reply.message ? reply.message : "Sonarr's Series couldn't be fetched");
        if (error)
            *error = bs_xstrdup(reply.message ? reply.message : "Its Series couldn't be fetched.");
        bs_source_reply_clear(&reply);
        bs_sync_sonarr_free(sync);
        return NULL;
    }
    bs_source_reply_clear(&reply);
    /* Only Series whose statistics moved since their Episodes were last
     * fetched, or that have none stored (every Series on the first sync or
     * after the cache was deleted; one whose last fetch failed), or every
     * Series on a full sweep. This reads catalog.db, which only decides what
     * to fetch: what is written to state.db for a fetched Series comes from
     * state.db and the answer. A Series the catalog wrongly takes for
     * fetched (a commit that reached catalog.db only) would miss its
     * Arrival; the commit mark (bs_sync_stores_agree) makes the next light
     * sync a full sweep then (ADR 0009). */
    sync->wanted = bs_xcalloc(sync->series.count + 1, sizeof *sync->wanted);
    for (size_t i = 0; i < sync->series.count; i++) {
        const bs_series *s = &sync->series.items[i];
        char *old = bs_catalog_series_stats(db, s->key);
        bool same = !full && old && strcmp(old, s->stats) == 0;
        free(old);
        if (!same)
            sync->wanted[sync->wanted_count++] = (wanted_series){.series = i};
    }
    return sync;
}

size_t bs_sync_sonarr_wanted(const bs_sonarr_sync *sync) { return sync->wanted_count; }

char *bs_sync_sonarr_episodes_url(const bs_sonarr_sync *sync, size_t i)
{
    return bs_sonarr_episodes_url(&sync->client, sync->series.items[sync->wanted[i].series].sonarr_id);
}

void bs_sync_sonarr_episodes_apply(bs_sonarr_sync *sync, size_t i, bs_http_response *response)
{
    if (i >= sync->wanted_count || sync->wanted[i].answered)
        return;
    wanted_series *w = &sync->wanted[i];
    const bs_series *s = &sync->series.items[w->series];
    w->answered = true;
    bs_source_reply reply;
    w->ok = bs_sonarr_episodes_from_response(&sync->client, s->sonarr_id, s->key, response, &w->episodes, &reply);
    if (!w->ok)
        BS_LOG_W("sync", "Sonarr: \"%s\" keeps its last good Episodes: %s", s->title,
                 reply.message ? reply.message : "its Episodes couldn't be fetched");
    bs_source_reply_clear(&reply);
}

/* ---- The commit mark (ADR 0009) -------------------------------------------- */

static char *mark_key(const char *source) { return bs_xasprintf("sync_mark_%s", source); }

bool bs_sync_stores_agree(sqlite3 *db, const char *source)
{
    char *key = mark_key(source);
    char *in_catalog = bs_catalog_info(db, key), *in_state = bs_state_info(db, key);
    bool agree = in_catalog && in_state ? strcmp(in_catalog, in_state) == 0 : !in_catalog && !in_state;
    free(in_catalog);
    free(in_state);
    free(key);
    return agree;
}

/* Inside the sync's transaction: when it changed any row since `before`
 * (sqlite3_total_changes64), or the two stores' marks differ, both get
 * state.db's mark + 1 (0 when absent). Worked out from state.db alone. An
 * unchanged sync writes nothing. */
static bool write_mark(sqlite3 *db, const char *source, sqlite3_int64 before, char **error)
{
    if (sqlite3_total_changes64(db) == before && bs_sync_stores_agree(db, source))
        return true;
    char *key = mark_key(source);
    char *old = bs_state_info(db, key);
    char *value = bs_xasprintf("%lld", (old ? strtoll(old, NULL, 10) : 0) + 1);
    bool ok = bs_state_set_info(db, key, value) && bs_catalog_set_info(db, key, value);
    if (!ok)
        *error = bs_xasprintf("writing the %s commit mark: %s", source, sqlite3_errmsg(db));
    free(old);
    free(value);
    free(key);
    return ok;
}

void bs_sync_sonarr_commit(bs_sonarr_sync *sync, sqlite3 *db, int64_t now_ms, bs_sync_result *out)
{
    *out = (bs_sync_result){.title_count = sync->series.count};
    /* A Series whose Episodes couldn't be fetched is stored with no
     * statistics, so every later sync, light or full, asks again until one
     * gets them (and after a restart too: the mark is in catalog.db). */
    for (size_t i = 0; i < sync->wanted_count; i++) {
        wanted_series *w = &sync->wanted[i];
        if (w->ok) {
            out->episodes_fetched++;
            out->episode_count += w->episodes.count;
            continue;
        }
        out->episodes_failed++;
        bs_series *s = &sync->series.items[w->series];
        free(s->stats);
        s->stats = NULL;
    }
    /* One transaction over catalog.db and the attached state.db (ADR 0009:
     * the state.db half is worked out from state.db and the fetched data). */
    if (!bs_db_begin(db, &out->error))
        goto done;
    sqlite3_int64 changes = sqlite3_total_changes64(db);
    bool ok = bs_catalog_replace_series(db, &sync->series, &out->changed, &out->error);
    for (size_t i = 0; ok && i < sync->wanted_count; i++) {
        const wanted_series *w = &sync->wanted[i];
        if (!w->ok)
            continue;
        bool changed = false;
        ok = bs_catalog_replace_episodes(db, &w->episodes, &changed, &out->error) &&
             bs_state_record_episode_sightings(db, &w->episodes, now_ms, &out->error);
        /* A Series re-fetched with nothing new (most of a full sweep) isn't a
         * change: no screen reloads for it. bs_catalog_replace_series has
         * already listed it if its record changed. */
        if (ok && changed)
            bs_ptr_list_push(&out->changed, bs_xstrdup(w->episodes.series_key));
    }
    if (ok)
        ok = write_mark(db, "sonarr", changes, &out->error);
    if (!ok || !bs_db_commit(db, &out->error)) {
        bs_db_rollback(db);
        bs_ptr_list_clear(&out->changed, free);
        goto done;
    }
    out->ok = true;
done:
    if (!out->ok)
        BS_LOG_W("sync", "Sonarr sync failed; keeping the last good catalog: %s", out->error);
}

void bs_sync_sonarr_free(bs_sonarr_sync *sync)
{
    if (!sync)
        return;
    for (size_t i = 0; i < sync->wanted_count; i++)
        bs_episode_list_clear(&sync->wanted[i].episodes);
    free(sync->wanted);
    bs_series_list_clear(&sync->series);
    free(sync);
}

/* ---- The quick check ------------------------------------------------------ */

static bs_source_client client_for(bs_source_kind kind, const bs_source_config *config)
{
    return kind == BS_SONARR ? bs_sonarr_client(NULL, config) : bs_radarr_client(NULL, config);
}

char *bs_sync_history_url(bs_source_kind kind, const bs_source_config *config, int64_t since_ms)
{
    bs_source_client client = client_for(kind, config);
    return bs_source_history_url(&client, since_ms);
}

bool bs_sync_history_apply(bs_source_kind kind, const bs_source_config *config, bs_http_response *response,
                           int64_t seen_ms, size_t *found, int64_t *newest_ms, bs_id_list *series_ids, char **error)
{
    *error = NULL;
    bs_source_client client = client_for(kind, config);
    bs_source_reply reply;
    bool ok = bs_source_history_from_response(&client, response, seen_ms, found, newest_ms, series_ids, &reply);
    if (!ok)
        *error = bs_xstrdup(reply.message ? reply.message : "Its history couldn't be fetched.");
    bs_source_reply_clear(&reply);
    return ok;
}
