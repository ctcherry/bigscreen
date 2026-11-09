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

#endif
