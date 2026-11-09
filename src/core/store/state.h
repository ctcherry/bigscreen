/*
 * State Store (state.db, precious): what bigscreen itself remembers, keyed
 * by outside ids only, outliving removal from the catalog.
 *
 * So far: Arrival and last-seen-without-file per Movie, and Watch State
 * (watched, Resume Point) per Movie. Library Rules read them
 * (bs_library_watch_state); the writes live here.
 *
 * ADR 0009: what is written here is worked out from state.db and the
 * Action or fetched data only, never from catalog.db's rows.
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

/* A manual mark (the Menu, or the page's Mark button) on the Movie or
 * Episode `key` at wall time `now_ms`:
 *   - watched: Watched (since now, unless it already was), Resume Point
 *     cleared;
 *   - unwatched: neither Watched nor a Resume Point.
 * The last-played time and duration are kept. */
bool bs_state_mark_watched(sqlite3 *db, const char *key, bool watched, int64_t now_ms, char **error);

/* What playback measured, saved about every 10 s and on pause and stop
 * (ticket 09): the Resume Point (`resume_ms` <= 0 clears it), the duration
 * (<= 0 keeps the one known) and the last-played time `now_ms`. Watched is
 * left as it is. The rules for what to save are in core/watch_rules.h. */
bool bs_state_save_playback(sqlite3 *db, const char *key, int64_t resume_ms, int64_t duration_ms, int64_t now_ms,
                            char **error);

#endif
