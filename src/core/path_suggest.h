/*
 * `bigscreen paths --share-root <dir>`: suggests a [[path_map]] rule for
 * every Sonarr and Radarr root folder. It asks each Catalog Source for its
 * root folders and one sample file per root folder, then searches the
 * folders under the share root (breadth-first, so the shallowest match
 * wins) for one holding the same trailing path components as the sample.
 * A root folder with no files yet is matched by its folder name instead.
 * It never writes the config.
 */
#ifndef BS_PATH_SUGGEST_H
#define BS_PATH_SUGGEST_H

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/util.h"

typedef struct bs_path_suggestion {
    bs_source_scope source; /* BS_SOURCE_SONARR or BS_SOURCE_RADARR */
    char *root_folder;      /* as the Catalog Source reports it */
    char *from;             /* root_folder without a trailing separator */
    char *sample;           /* the sample file as reported, or NULL */
    char *looked_for;       /* sample's path below the root folder, or its folder name */
    char *to;               /* the matching folder on the share, or NULL */
    bool by_name;           /* matched by folder name only (no files yet) */
} bs_path_suggestion;

typedef struct bs_path_suggestions {
    bs_path_suggestion *items;
    size_t count;
    bs_ptr_list problems; /* char *: one sentence per source or share problem */
    bool search_cut_short; /* gave up after BS_PATHS_SEARCH_MAX_DIRS folders */
} bs_path_suggestions;

/* Never returns NULL. */
bs_path_suggestions *bs_path_suggest(const bs_config *config, const bs_fs_port *fs, const bs_http_port *http,
                                     const char *share_root);
void bs_path_suggestions_free(bs_path_suggestions *suggestions);

#endif
