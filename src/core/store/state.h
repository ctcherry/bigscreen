/*
 * State Store (state.db, precious): what bigscreen itself remembers, keyed
 * by outside ids only, outliving removal from the catalog.
 *
 * So far: Arrival and last-seen-without-file per Movie.
 */
#ifndef BS_STATE_H
#define BS_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include <sqlite3.h>

#include "core/sources/radarr_movie.h"

/* Records that Catalog Sync saw `movies` at wall time `now_ms`, updating
 * each Movie's Arrival:
 *   - first sight with a file: Arrival = the file's dateAdded;
 *   - no file -> file: dateAdded, but no earlier than the last time
 *     bigscreen saw the Movie without a file;
 *   - file -> file (an upgrade, or no change): Arrival stays;
 *   - without a file: remembers `now_ms` as the last sighting without one.
 * A file with no usable dateAdded counts as added at `now_ms`. Movies not
 * in the list are left alone. Must run inside the sync's transaction, on a
 * connection that can see state.db's tables. */
bool bs_state_record_movie_sightings(sqlite3 *db, const bs_movie_list *movies, int64_t now_ms, char **error);

#endif
