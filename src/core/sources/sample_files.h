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
 */
#ifndef BS_SOURCES_SAMPLE_FILES_H
#define BS_SOURCES_SAMPLE_FILES_H

#include "core/sources/client.h"

typedef struct bs_sample_files {
    char **paths; /* parallel to the root folders; NULL: no file under it */
    size_t count;
} bs_sample_files;

/* False (with `reply` holding the sentence) when the source couldn't be
 * asked; `out` then has every path NULL. */
bool bs_sample_files_find(const bs_source_client *client, const bs_root_folders *folders, bs_sample_files *out,
                          bs_source_reply *reply);
void bs_sample_files_clear(bs_sample_files *files);

/* The same search in steps, for the background check that can't block on
 * HTTP (core/background_checks.c). */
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

#endif
