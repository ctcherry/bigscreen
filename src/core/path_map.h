/*
 * Path Mapping: rewrites a file path as a Catalog Source reports it into
 * the path of the same file on the Media Share.
 *
 * A pure function of the [[path_map]] rules, the source and the path:
 *   - backslashes become '/', and each component is matched in NFC (the
 *     output keeps the remaining components' own bytes);
 *   - the longest matching `from` wins, whatever the rule order, and only
 *     at a path-component boundary (/data/tv never matches /data/tvshows);
 *   - a rule with a `source` applies only to that source, and beats a
 *     rule for both sources with the same `from`;
 *   - case is folded only when `from` is Windows-style (a drive letter
 *     such as D:\ or a UNC path such as \\nas\media).
 * A path no rule matches is an error: it is never passed through.
 *
 * Used by `bigscreen paths`, the startup checks, Play and --check --files.
 */
#ifndef BS_PATH_MAP_H
#define BS_PATH_MAP_H

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"

/* `source` is BS_SOURCE_SONARR or BS_SOURCE_RADARR. Returns the Media
 * Share path (free it), or NULL when no rule matches. When `rule_index` is
 * not NULL it receives the 0-based index of the rule used. */
char *bs_path_map(const bs_path_rule *rules, size_t count, bs_source_scope source, const char *path,
                  size_t *rule_index);

/* The part of `path` below the folder `from`, with the same matching rules
 * (normalisation, component boundary, Windows case folding): "" when they
 * are the same folder, NULL when `path` isn't under `from`. Free it. */
char *bs_path_below(const char *from, const char *path);

/* True when `a` and `b` name the same folder by the matcher's own
 * comparison (normalisation, doubled or trailing separators, Windows case
 * folding). */
bool bs_path_same_folder(const char *a, const char *b);

#endif
