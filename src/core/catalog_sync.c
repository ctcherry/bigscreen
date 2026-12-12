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
    free(result->episodes_error);
    bs_ptr_list_clear(&result->changed, free);
    *result = (bs_sync_result){0};
}

char *bs_sync_radarr_light_url(const bs_source_config *radarr)
{
    bs_source_client client = bs_radarr_client(NULL, radarr);
    return bs_radarr_movies_url(&client);
}

char *bs_sync_body_mark(const char *body, size_t len)
{
    return bs_xasprintf("%zu:%zu:%016llx", bs_catalog_migration_count, len,
                        (unsigned long long)bs_hash64(body ? body : "", body ? len : 0));
}

#define RADARR_MARK "sync_mark_radarr"

/* ---- An empty reply (catalog_sync.h) ---------------------------------------- */

static char *empty_key(const char *source) { return bs_xasprintf("empty_reply_%s", source); }

/* A reply with no Titles from a source whose catalog table has some: true
 * (hold it) the first time, after noting it in catalog.db. */
static bool hold_empty(sqlite3 *db, const char *source, size_t count, bool had_titles)
{
    if (count || !had_titles)
        return false;
    char *key = empty_key(source), *seen = bs_catalog_info(db, key);
    bool hold = !seen;
    if (hold && !bs_catalog_set_info(db, key, "1"))
        BS_LOG_W("sync", "couldn't note the empty %s reply: %s", source, sqlite3_errmsg(db));
    if (hold)
        BS_LOG_W("sync", "%s reports no Titles; keeping the last good catalog until it says so again", source);
    else
        BS_LOG_I("sync", "%s reports no Titles again; believing it", source);
    free(seen);
    free(key);
    return hold;
}

/* A good sync: the count starts again. Only a note that is there is
 * deleted, so this writes nothing otherwise. False with *error (free it)
 * on a write error. */
static bool forget_empty(sqlite3 *db, const char *source, char **error)
{
    char *key = empty_key(source), *seen = bs_catalog_info(db, key);
    bool ok = !seen || bs_catalog_set_info(db, key, NULL);
    if (!ok)
        *error = bs_xasprintf("forgetting the empty %s reply: %s", source, sqlite3_errmsg(db));
    free(seen);
    free(key);
    return ok;
}

bool bs_sync_radarr_unchanged(sqlite3 *db, const char *mark)
{
    char *in_catalog = bs_catalog_info(db, RADARR_MARK), *in_state = bs_state_info(db, RADARR_MARK);
    bool same = mark && in_catalog && in_state && strcmp(in_catalog, mark) == 0 && strcmp(in_state, mark) == 0;
    free(in_catalog);
    free(in_state);
    char *error = NULL;
    if (same && !forget_empty(db, "radarr", &error))
        BS_LOG_W("sync", "%s", error);
    free(error);
    return same;
}

bool bs_sync_radarr_parse(const bs_source_config *radarr, bs_http_response *response, bs_movie_list *movies,
                          char **error)
{
    *movies = (bs_movie_list){0};
    *error = NULL;
    bs_source_client client = bs_radarr_client(NULL, radarr);
    bs_source_reply reply;
    bool fetched = bs_radarr_movies_from_response(&client, response, movies, &reply);
    if (!fetched) {
        *error = bs_xstrdup(reply.message ? reply.message : "Radarr's Movies couldn't be fetched");
        BS_LOG_W("sync", "Radarr sync failed; keeping the last good catalog: %s", *error);
    }
    bs_source_reply_clear(&reply);
    return fetched;
}

/* Inside the commit's transaction: `mark` to both stores, where it isn't
 * already (an unchanged sweep writes nothing); NULL removes it from both. */
static bool write_radarr_mark(sqlite3 *db, const char *mark, char **error)
{
    char *in_catalog = bs_catalog_info(db, RADARR_MARK), *in_state = bs_state_info(db, RADARR_MARK);
    bool ok = true;
    if (mark ? !in_state || strcmp(in_state, mark) != 0 : in_state != NULL)
        ok = bs_state_set_info(db, RADARR_MARK, mark);
    if (ok && (mark ? !in_catalog || strcmp(in_catalog, mark) != 0 : in_catalog != NULL))
        ok = bs_catalog_set_info(db, RADARR_MARK, mark);
    if (!ok)
        *error = bs_xasprintf("writing the radarr commit mark: %s", sqlite3_errmsg(db));
    free(in_catalog);
    free(in_state);
    return ok;
}

void bs_sync_radarr_commit(sqlite3 *db, const bs_movie_list *movies, int64_t now_ms, const char *mark,
                           bs_sync_result *out)
{
    *out = (bs_sync_result){.title_count = movies->count};
    if (hold_empty(db, "radarr", movies->count, bs_catalog_has_movies(db))) {
        out->held_empty = true;
        out->error = bs_xstrdup("Radarr reported no Movies.");
        return;
    }
    /* One transaction over catalog.db and the attached state.db. In WAL mode
     * the commit is atomic per file only; ADR 0009 says why that's safe. */
    bool repairing = !bs_sync_stores_agree(db, "radarr");
    if (!bs_db_begin(db, &out->error))
        goto done;
    if (!bs_catalog_replace_movies(db, movies, &out->changed, &out->error) ||
        !bs_state_record_movie_sightings(db, movies, now_ms, &out->error) ||
        !bs_catalog_prune_unplayable(db, false, &out->error) || !write_radarr_mark(db, mark, &out->error) ||
        !forget_empty(db, "radarr", &out->error) || !bs_db_commit(db, &out->error)) {
        bs_db_rollback(db);
        bs_ptr_list_clear(&out->changed, free);
        goto done;
    }
    out->ok = true;
    out->repaired = repairing;
done:
    if (!out->ok)
        BS_LOG_W("sync", "Radarr sync failed; keeping the last good catalog: %s", out->error);
}

/* ---- Sonarr --------------------------------------------------------------- */

/* One Series whose Episodes are being fetched. */
typedef struct wanted_series {
    size_t series; /* index into bs_sonarr_sync.series */
    bool answered;
    bool ok;
    char *error; /* why the fetch failed, when answered && !ok */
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
                                            bool full, bool *held_empty, char **error)
{
    if (error)
        *error = NULL;
    if (held_empty)
        *held_empty = false;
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
    if (hold_empty(db, "sonarr", sync->series.count, bs_catalog_has_series(db))) {
        if (held_empty)
            *held_empty = true;
        if (error)
            *error = bs_xstrdup("Sonarr reported no Series.");
        bs_sync_sonarr_free(sync);
        return NULL;
    }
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
        /* A full sweep fetches every Series whatever its statistics. */
        char *old = full ? NULL : bs_catalog_series_stats(db, s->key);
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

static bool episodes_have_a_file(const bs_episode_list *list)
{
    for (size_t i = 0; i < list->count; i++)
        if (list->items[i].file_id)
            return true;
    return false;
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
    /* A list with no playable Episode for a Series Sonarr says has files
     * (an empty array, every record unreadable, the files left out) would
     * replace good Episodes with nothing to play: taken as a failed fetch,
     * so the last good Episodes stay and the next sync asks again. */
    if (w->ok && s->file_count > 0 && !episodes_have_a_file(&w->episodes)) {
        w->ok = false;
        bs_source_reply_clear(&reply);
        reply.message = bs_xasprintf("Sonarr listed no Episode files for it, though it counts %lld.",
                                     (long long)s->file_count);
    }
    if (!w->ok) {
        BS_LOG_W("sync", "Sonarr: \"%s\" keeps its last good Episodes: %s", s->title,
                 reply.message ? reply.message : "its Episodes couldn't be fetched");
        w->error = bs_xstrdup(reply.message ? reply.message : "Its Episodes couldn't be fetched.");
    }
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
        /* The first failure's reason goes to the Notice (sync_runner.c). */
        if (!out->episodes_failed++)
            out->episodes_error = bs_xstrdup(w->error ? w->error : "Its Episodes couldn't be fetched.");
        bs_series *s = &sync->series.items[w->series];
        free(s->stats);
        s->stats = NULL;
    }
    /* One transaction over catalog.db and the attached state.db (ADR 0009:
     * the state.db half is worked out from state.db and the fetched data). */
    bool repairing = !bs_sync_stores_agree(db, "sonarr");
    if (!bs_db_begin(db, &out->error))
        goto done;
    sqlite3_int64 changes = sqlite3_total_changes64(db);
    bool watch_moved = false;
    bool ok = bs_catalog_replace_series(db, &sync->series, &out->changed, &out->error);
    for (size_t i = 0; ok && i < sync->wanted_count; i++) {
        const wanted_series *w = &sync->wanted[i];
        if (!w->ok)
            continue;
        bool changed = false;
        ok = bs_catalog_replace_episodes(db, &w->episodes, &changed, &out->error) &&
             bs_state_record_episode_sightings(db, &w->episodes, now_ms, &watch_moved, &out->error);
        /* A Series re-fetched with nothing new (most of a full sweep) isn't a
         * change: no screen reloads for it. bs_catalog_replace_series has
         * already listed it if its record changed. */
        if (ok && changed)
            bs_ptr_list_push(&out->changed, bs_xstrdup(w->episodes.series_key));
    }
    /* Marks on files Sonarr no longer has. A Series whose fetch failed kept
     * its Episodes above, so its marks still match and stay. */
    if (ok)
        ok = bs_catalog_prune_unplayable(db, true, &out->error);
    if (ok)
        ok = write_mark(db, "sonarr", changes, &out->error);
    /* After the mark: removing the note isn't a change of the catalog's. */
    if (ok)
        ok = forget_empty(db, "sonarr", &out->error);
    if (!ok || !bs_db_commit(db, &out->error)) {
        bs_db_rollback(db);
        bs_ptr_list_clear(&out->changed, free);
        goto done;
    }
    out->ok = true;
    out->repaired = repairing;
    out->watch_moved = watch_moved;
done:
    if (!out->ok)
        BS_LOG_W("sync", "Sonarr sync failed; keeping the last good catalog: %s", out->error);
}

void bs_sync_sonarr_free(bs_sonarr_sync *sync)
{
    if (!sync)
        return;
    for (size_t i = 0; i < sync->wanted_count; i++) {
        bs_episode_list_clear(&sync->wanted[i].episodes);
        free(sync->wanted[i].error);
    }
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
