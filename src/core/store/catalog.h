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
#include "core/util.h"

/* Makes the movie table exactly `movies`: inserts new Movies, updates
 * changed ones and deletes those Radarr no longer has. Pushes the key
 * (char *, free it) of every inserted, changed or removed Movie onto
 * `changed`. Must run inside a transaction. */
bool bs_catalog_replace_movies(sqlite3 *db, const bs_movie_list *movies, bs_ptr_list *changed, char **error);

#endif
