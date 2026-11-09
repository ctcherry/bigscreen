/*
 * Catalog Store (catalog.db, rebuildable): what the Catalog Sources say
 * exists. Writes come only from Catalog Sync, inside its transaction;
 * reads go through Library Rules (core/library.h).
 */
#ifndef BS_CATALOG_H
#define BS_CATALOG_H

#include <stdbool.h>

#include <sqlite3.h>

#include "core/sources/radarr_movie.h"
#include "core/sources/sonarr_series.h"
#include "core/util.h"

/* Makes the movie table exactly `movies`: inserts new Movies, updates
 * changed ones and deletes those Radarr no longer has. Pushes the key
 * (char *, free it) of every inserted, changed or removed Movie onto
 * `changed`. Must run inside a transaction. */
bool bs_catalog_replace_movies(sqlite3 *db, const bs_movie_list *movies, bs_ptr_list *changed, char **error);

/* Makes the series table exactly `series`: inserts new Series, updates
 * changed ones (their record or their stats), and deletes those Sonarr no
 * longer has together with their Episodes and files. Pushes the key of
 * every inserted, changed or removed Series onto `changed`. Must run inside
 * a transaction. */
bool bs_catalog_replace_series(sqlite3 *db, const bs_series_list *series, bs_ptr_list *changed, char **error);
/* Replaces one Series' Episodes and files with a freshly fetched list. Must
 * run inside a transaction. */
bool bs_catalog_replace_episodes(sqlite3 *db, const bs_episode_list *episodes, char **error);
/* The stats the catalog recorded for a Series when its Episodes were last
 * fetched (malloc'd), or NULL when it has none. */
char *bs_catalog_series_stats(sqlite3 *db, const char *key);

#endif
