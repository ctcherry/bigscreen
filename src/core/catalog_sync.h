/*
 * Catalog Sync: brings the Catalog Store up to date from a Catalog Source
 * and records what bigscreen saw in the State Store (Arrival), committing
 * both in one transaction. Sources sync independently; a failed sync
 * leaves the last good copy untouched.
 *
 * Three kinds of check (sync_runner.c schedules them):
 *   - quick check: history/since on a source; anything that may have
 *     changed a file escalates to a light sync of that source;
 *   - light sync: Radarr's /movie in one call (not parsed again when it is
 *     the reply already stored); Sonarr's /series, then one
 *     /episode call per Series whose statistics or folder changed or that
 *     has none stored (all of them on the first sync; a Series history
 *     named or whose last fetch failed), parsed as each answer arrives and
 *     committed together;
 *   - full sweep: the same with every Series' Episodes fetched.
 */
#ifndef BS_CATALOG_SYNC_H
#define BS_CATALOG_SYNC_H

#include <stdbool.h>
#include <stdint.h>

#include <sqlite3.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/sources/client.h"
#include "core/sources/radarr_movie.h"
#include "core/util.h"

typedef struct bs_sync_result {
    bool ok;
    char *error;          /* one sentence when !ok */
    size_t title_count;   /* Titles the source reported */
    bs_ptr_list changed;  /* char * outside ids of new, changed and removed Titles */
    /* Sonarr only: Series whose Episodes were fetched, and how many of
     * those fetches failed (each keeps its old Episodes); Episodes written. */
    size_t episodes_fetched;
    size_t episodes_failed;
    size_t episode_count;
    /* Sonarr only: why the first failed Episode fetch failed (one
     * sentence), when episodes_failed > 0; else NULL. */
    char *episodes_error;
    /* Radarr only: the reply was empty and is held (see "An empty reply"
     * below); !ok, nothing written but the note. */
    bool held_empty;
    /* The two stores' commit marks disagreed before this commit (a half
     * saved one, ADR 0009), so it may have written Arrivals the screens
     * don't show yet although `changed` is empty (Codex R2D3). */
    bool repaired;
    /* The carry-over moved or merged Watch State rows from fallback keys
     * (state.c), which the screens show although `changed` (which also
     * asks for art) may be empty (Codex R3C-2). Sonarr only. */
    bool watch_moved;
} bs_sync_result;

/* An empty reply (code review CD-11). A source whose catalog table has
 * Titles and that reports none (a reply that parsed and gave no usable
 * record) is not believed the first time: catalog.db's store_info gets
 * empty_reply_<source>, nothing else is written, and the sync fails as
 * held. The next reply that says the same is believed, as is one after a
 * restart (the note is in catalog.db). Every good commit removes the note,
 * so a good non-empty sync in between starts the count again. A source
 * that never had Titles is believed at once. */

void bs_sync_result_clear(bs_sync_result *result);

/* Light sync of Radarr's Movies, around the asynchronous HTTP port: the
 * request to start (its URL, malloc'd; fetch it with the Radarr API key and
 * BS_HTTP_CATALOG_TIMEOUT_MS), then its answer parsed (touching no store)
 * and committed. `db` is the catalog connection with state.db attached
 * (see bs_db_attach); `now_ms` is wall-clock time.
 *
 * Each commit writes the body's mark (bs_sync_body_mark) as
 * sync_mark_radarr to both stores' store_info, inside its transaction. A
 * light sync whose reply carries the mark both stores hold
 * (bs_sync_radarr_unchanged) is the reply already stored: it is neither
 * parsed nor committed. When the two stores disagree the last commit was
 * only half saved, and the reply is committed in full to heal it (ADR
 * 0009). A full sweep always commits. */
char *bs_sync_radarr_light_url(const bs_source_config *radarr);
/* "<catalog migrations>:<length>:<16 hex digits>" for a reply body: a new
 * build that adds a catalog column parses an unchanged reply again.
 * malloc'd. */
char *bs_sync_body_mark(const char *body, size_t len);
/* Whether both stores hold `mark` from Radarr's last commit. When they do,
 * the reply counts as a good sync that wrote nothing, so an empty reply
 * held since is forgotten (the one write it makes). */
bool bs_sync_radarr_unchanged(sqlite3 *db, const char *mark);
/* The answer parsed. False with *error (free it) when the fetch or the
 * parse failed. Takes the response's body. Touches no store. */
bool bs_sync_radarr_parse(const bs_source_config *radarr, bs_http_response *response, bs_movie_list *movies,
                          char **error);
/* The Movies and their Arrival in one transaction, with `mark` written to
 * both stores' store_info in it (NULL removes Radarr's mark from both). An
 * empty list from a source that had Movies may be held instead
 * (out->held_empty). */
void bs_sync_radarr_commit(sqlite3 *db, const bs_movie_list *movies, int64_t now_ms, const char *mark,
                           bs_sync_result *out);

/* Light sync of Sonarr, in steps around the asynchronous HTTP port (every
 * request fetched with the Sonarr API key and BS_HTTP_CATALOG_TIMEOUT_MS):
 *
 *   1. bs_sync_sonarr_series_url: the /series request to start.
 *   2. bs_sync_sonarr_series_apply: its answer parsed. It compares each
 *      Series' statistics with what the catalog recorded and returns a sync
 *      in progress (NULL, logged, when the fetch or parse failed).
 *      bs_sync_sonarr_wanted Series need their Episodes:
 *      bs_sync_sonarr_episodes_url(sync, i) for i < wanted.
 *   3. bs_sync_sonarr_episodes_apply(sync, i, answer) for each answer, in
 *      any order: parsed into memory at once. A failed fetch is logged and
 *      that Series keeps its old Episodes and is stored with no statistics,
 *      so every later sync (light or full, after a restart too) fetches it
 *      until one succeeds; it doesn't fail the sync, but the result
 *      counts it (episodes_failed) with the first reason (episodes_error).
 *   4. bs_sync_sonarr_commit once every answer is in: the Series list and
 *      the fetched Episodes, with Arrival, in one transaction. When it
 *      changed anything (or the stores disagree), it also writes the
 *      commit mark, sync_mark_sonarr, to both stores' store_info: state.db's
 *      value + 1, so the two are equal after a whole commit.
 *
 * Nothing is written before step 4, and a failure there writes nothing.
 *
 * A commit is atomic per file only (ADR 0009). bs_sync_stores_agree says
 * whether both stores hold the same commit mark of `source` ("sonarr"), or
 * neither holds one; when they don't, the last commit was only half saved
 * and the next light sync must be a full sweep to heal it. */
typedef struct bs_sonarr_sync bs_sonarr_sync;

char *bs_sync_sonarr_series_url(const bs_source_config *sonarr);
/* `full` (a full sweep) wants every Series' Episodes, whatever their
 * statistics. On failure returns NULL and, when `error` isn't NULL, sets it
 * to the client's one-sentence reason (free it). An empty Series list from
 * a source that had Series may be held (see "An empty reply"): NULL with
 * *held_empty set. */
bs_sonarr_sync *bs_sync_sonarr_series_apply(sqlite3 *db, const bs_source_config *sonarr, bs_http_response *response,
                                            bool full, bool *held_empty, char **error);
size_t bs_sync_sonarr_wanted(const bs_sonarr_sync *sync);
char *bs_sync_sonarr_episodes_url(const bs_sonarr_sync *sync, size_t i);
void bs_sync_sonarr_episodes_apply(bs_sonarr_sync *sync, size_t i, bs_http_response *response);
void bs_sync_sonarr_commit(bs_sonarr_sync *sync, sqlite3 *db, int64_t now_ms, bs_sync_result *out);
void bs_sync_sonarr_free(bs_sonarr_sync *sync);
bool bs_sync_stores_agree(sqlite3 *db, const char *source);

/* The quick check on either source, around the asynchronous HTTP port: the
 * history/since request for everything since `since_ms` (wall clock; fetch
 * it with the source's API key and BS_HTTP_TIMEOUT_MS), then its answer.
 * True with *found = how many records may have changed a file (those dated
 * after `seen_ms` only, -1 for all), *newest_ms = the newest record date,
 * on the source's clock (-1 for none), and, when `series_ids` isn't NULL,
 * the Sonarr ids of the Series those records name added to it (clear it
 * with bs_id_list_clear); false with the one-sentence reason in *error
 * (free it). Writes nothing. */
char *bs_sync_history_url(bs_source_kind kind, const bs_source_config *config, int64_t since_ms);
bool bs_sync_history_apply(bs_source_kind kind, const bs_source_config *config, bs_http_response *response,
                           int64_t seen_ms, size_t *found, int64_t *newest_ms, bs_id_list *series_ids, char **error);

#endif
