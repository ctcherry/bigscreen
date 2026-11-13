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
 * changed ones, writes each one's stats (NULL marks a Series whose Episodes
 * the next sync fetches whatever its statistics), and deletes those Sonarr
 * no longer has together with their Episodes and files. Pushes the key of
 * every inserted, removed or changed Series onto `changed`; a change of
 * stats alone isn't one. Must run inside a transaction. */
bool bs_catalog_replace_series(sqlite3 *db, const bs_series_list *series, bs_ptr_list *changed, char **error);
/* Replaces one Series' Episodes and files with a freshly fetched list;
 * *changed says whether anything differed (an identical list is left as it
 * is). Must run inside a transaction. */
bool bs_catalog_replace_episodes(sqlite3 *db, const bs_episode_list *episodes, bool *changed, char **error);
/* Marks the Series with these Sonarr ids so the next sync fetches their
 * Episodes whatever their statistics (stats = NULL). Ids the catalog
 * doesn't have are skipped. False with *error (free it) on a write error. */
bool bs_catalog_want_series(sqlite3 *db, const int64_t *sonarr_ids, size_t count, char **error);
/* The stats the catalog recorded for a Series when its Episodes were last
 * fetched (malloc'd), or NULL when it has none: never fetched, or marked to
 * be fetched again. */
char *bs_catalog_series_stats(sqlite3 *db, const char *key);
/* The wall-clock ms of the last good sync of a Catalog Source ("radarr",
 * "sonarr"), kept in catalog.db's store_info so "Showing your library as of
 * 2 hours ago" survives a restart. Rebuildable like the rest of catalog.db:
 * losing it only loses the age. Not part of a sync's transaction. */
bool bs_catalog_record_sync(sqlite3 *db, const char *source, int64_t now_ms);
bool bs_catalog_last_sync(sqlite3 *db, const char *source, int64_t *ms);
/* The same for the last good full sweep (ticket 17), as
 * last_full_sweep_<source>: a startup sweeps when it is older than
 * full_sweep_interval. Losing it costs one early sweep. */
bool bs_catalog_record_full_sweep(sqlite3 *db, const char *source, int64_t now_ms);
bool bs_catalog_last_full_sweep(sqlite3 *db, const char *source, int64_t *ms);
/* A value in catalog.db's store_info (main.store_info): malloc'd, or NULL
 * when there is none (or on a read error). Setting NULL deletes the entry;
 * false on a write error. */
char *bs_catalog_info(sqlite3 *db, const char *key);
bool bs_catalog_set_info(sqlite3 *db, const char *key, const char *value);
/* Whether catalog.db holds any Movie (with a file or not) / any Series:
 * the source had Titles, so an empty reply from it isn't believed at once
 * (catalog_sync.h). False on a read error. */
bool bs_catalog_has_movies(sqlite3 *db);
bool bs_catalog_has_series(sqlite3 *db);
/* The file_path (as Radarr reports it, char *, free each) of every Movie
 * that has a file. */
void bs_catalog_movie_file_paths(sqlite3 *db, bs_ptr_list *paths);

/* ---- Unplayable (ticket 21) ------------------------------------------------- */
/* The one write to catalog.db outside Catalog Sync: Play's result for one
 * file. `path` is the Media Share path; size and date_added_ms as the
 * catalog has them (-1 when unknown). Set records why the file failed
 * (a bs_failure id, core/failure.h, and an optional detail); clear forgets
 * every mark on that path, whatever size or date it was for. Each returns
 * false and sets *error (free it) on failure; clear sets *cleared when a
 * mark went away. Reads go through Library Rules (bs_library_unplayable). */
bool bs_catalog_set_unplayable(sqlite3 *db, const char *path, int64_t size, int64_t date_added_ms, const char *reason,
                               const char *detail, char **error);
bool bs_catalog_clear_unplayable(sqlite3 *db, const char *path, bool *cleared, char **error);

#endif
