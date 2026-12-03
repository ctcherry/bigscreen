/*
 * State Store (state.db, precious): what bigscreen itself remembers, keyed
 * by outside ids only, outliving removal from the catalog.
 *
 * So far: Arrival and last-seen-without-file per Movie and Episode, Watch
 * State (watched, Resume Point) per Movie and Episode, and the last watch
 * activity per Series (series_state, which also holds the Follow State that
 * ticket 16 sets). Library Rules read them; the writes live here.
 *
 * ADR 0009: what is written here is worked out from state.db and the
 * Action or fetched data only, never from catalog.db's rows.
 */
#ifndef BS_STATE_H
#define BS_STATE_H

#include <stdbool.h>
#include <stdint.h>

#include <sqlite3.h>

#include "core/library.h"
#include "core/sources/radarr_movie.h"
#include "core/track_rules.h"
#include "core/sources/sonarr_series.h"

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

/* The same for one Series' freshly fetched Episodes (episode_arrival), by
 * the same rules, with the Episode's file's dateAdded. First, for every
 * Episode that has a tvdbId, any Watch State or Arrival row still stored
 * under its fallback key (Season and episode number, from before Sonarr
 * knew the tvdbId) moves to its tvdb key, unless that key has a row of its
 * own already. Must run inside the sync's transaction. Sets *watch_moved
 * (never clears it) when that moved or merged a Watch State row: the
 * screens show it although the catalog didn't change (Codex R3C-2). */
bool bs_state_record_episode_sightings(sqlite3 *db, const bs_episode_list *episodes, int64_t now_ms, bool *watch_moved,
                                       char **error);

/* A Series' last watch activity (wayfinder 04: an Episode becoming Watched
 * or getting a Resume Point) is now `now_ms`. */
bool bs_state_touch_series_activity(sqlite3 *db, const char *series_key, int64_t now_ms, char **error);

/* The Household chose a Follow State for a Series (ticket 16). Written
 * from the Action alone. Automatic keeps the row, so the last activity
 * survives. */
bool bs_state_set_follow(sqlite3 *db, const char *series_key, bs_follow_state follow, char **error);

/* Forgets a Series' last watch activity (marking the whole Series
 * unwatched), so the 6-month clause stops offering it in Next Up. */
bool bs_state_clear_series_activity(sqlite3 *db, const char *series_key, char **error);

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

/* Remembers a grid's sort and Unwatched filter ("movies" or "series"); read
 * back with bs_library_grid_prefs. Written from the Action alone (ADR 0009). */
bool bs_state_save_grid_prefs(sqlite3 *db, const char *grid, bs_grid_prefs prefs, char **error);
/* The track choices remembered for a Movie or a Series (its key); false
 * when nothing is. Subtitle kinds other than full/SDH/forced/off aren't
 * stored (ticket 13). */
bool bs_state_track_memory(sqlite3 *db, const char *key, bs_track_memory *out);
/* The Household picked the audio / subtitles during playback: remember it
 * for `key`, leaving the other half as it is. `lang` is normalized. Only
 * explicit picks are remembered, never what the rules chose (ticket 50). */
bool bs_state_remember_audio(sqlite3 *db, const char *key, const char *lang, char **error);
bool bs_state_remember_subtitles(sqlite3 *db, const char *key, const char *lang, bs_track_kind kind, char **error);
/* The Household picked Auto: forget the audio / subtitles pick for `key`
 * (the other half stays; a row left empty goes). */
bool bs_state_forget_audio(sqlite3 *db, const char *key, char **error);
bool bs_state_forget_subtitles(sqlite3 *db, const char *key, char **error);

/* HDR output (ADR 0014): whether the Household turned HDR off for this
 * Movie or Series (the Playback Overlay's HDR item), and remembering that
 * choice. Written from the Action alone. */
bool bs_state_hdr_off(sqlite3 *db, const char *key);
bool bs_state_remember_hdr(sqlite3 *db, const char *key, bool off, char **error);

/* A value in state.db's store_info (state.store_info, through the catalog
 * connection's attach): malloc'd, or NULL when there is none (or on a read
 * error). Setting NULL deletes the entry; false on a write error. */
char *bs_state_info(sqlite3 *db, const char *key);
bool bs_state_set_info(sqlite3 *db, const char *key, const char *value);

#endif
