/*
 * One sample file per root folder, as the Catalog Source reports its path,
 * for the startup check and `bigscreen paths`.
 *
 *   Radarr: the first Movie in GET /movie whose movieFile.path is under the
 *           root folder (only that field is read; Movie records are Catalog
 *           Sync's business).
 *   Sonarr: the first Series in GET /series under the root folder that has
 *           Episode files, then the first path from
 *           GET /episodefile?seriesId=N.
 *
 * The rule is written once, as a search in steps (bs_sample_search) that
 * says which GET to make next and takes its answer; bs_sample_files_find
 * is that search with blocking GETs.
 */
#ifndef BS_SOURCES_SAMPLE_FILES_H
#define BS_SOURCES_SAMPLE_FILES_H

#include "core/sources/client.h"

typedef struct bs_sample_files {
    char **paths; /* parallel to the root folders; NULL: no file under it */
    size_t count;
} bs_sample_files;

/* False (with `reply` holding the sentence) when the source couldn't be
 * asked; `out` then has only the paths found before that (often none). */
bool bs_sample_files_find(const bs_source_client *client, const bs_root_folders *folders, bs_sample_files *out,
                          bs_source_reply *reply);
void bs_sample_files_clear(bs_sample_files *files);

/* The pieces, for a caller that has paths from elsewhere (the catalog). */
void bs_sample_files_init(bs_sample_files *out, size_t folder_count);
/* Records `path` as the sample of the root folder holding it, unless that
 * folder has one. True once every folder has one. */
bool bs_sample_files_offer(const bs_root_folders *folders, bs_sample_files *files, const char *path);

/* Sonarr: the Series worth asking /episodefile about, in /series order, at
 * most BS_SAMPLE_SERIES_TRIES per root folder. False when `json` isn't an
 * array. */
typedef struct bs_sample_candidate {
    int64_t series_id;
    size_t folder; /* index into the root folders */
} bs_sample_candidate;
typedef struct bs_sample_candidates {
    bs_sample_candidate *items;
    size_t count;
} bs_sample_candidates;
bool bs_sample_candidates_from_series(const bs_root_folders *folders, const char *json, size_t len,
                                      bs_sample_candidates *out);
/* The first path in an /episodefile reply (malloc'd), or NULL for none.
 * False when `json` isn't an array. */
bool bs_episode_files_first_path(const char *json, size_t len, char **path);

/* The search for one sample file per root folder by asking the source, in
 * steps: Radarr with one GET /movie; Sonarr with GET /series, then
 * GET /episodefile?seriesId=N for the Series under each root folder that
 * have Episode files, in /series order, at most BS_SAMPLE_SERIES_TRIES per
 * folder and none for a folder that already has its sample. */
typedef struct bs_sample_search {
    bs_source_kind kind;
    const bs_root_folders *folders; /* borrowed: outlives the search */
    bs_sample_files files;
    bs_sample_candidates candidates; /* Sonarr */
    size_t next_candidate;
    int phase;     /* 0: the list isn't asked yet; 1: it is out; 2: Episode files; 3: over */
    char path[64]; /* the GET that is out */
} bs_sample_search;

void bs_sample_search_begin(bs_sample_search *search, bs_source_kind kind, const bs_root_folders *folders);
/* The next GET: its path (the search's, valid until the next call) and its
 * timeout. false: the search is over and bs_sample_search_files has it.
 * Call it once per answer. */
bool bs_sample_search_next(bs_sample_search *search, const char **path, int *timeout_ms);
/* The body of the good answer to that GET. false: not the JSON expected
 * (the search is then over). */
bool bs_sample_search_answer(bs_sample_search *search, const char *body, size_t len);
/* The samples so far, parallel to the root folders. The search's. */
const bs_sample_files *bs_sample_search_files(const bs_sample_search *search);
void bs_sample_search_end(bs_sample_search *search);

#endif
