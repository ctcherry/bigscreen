/*
 * Catalog Store (catalog.db, rebuildable): what the Catalog Sources say
 * exists. Writes come only from Catalog Sync, inside its transaction;
 * reads go through Library Rules (core/library.h).
 */
#ifndef BS_CATALOG_H
#define BS_CATALOG_H

#include <stdbool.h>

#include <sqlite3.h>

#include "core/config.h"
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
/* One Episode file path (as Sonarr reports it; char *, free each) for each
 * Series that has a file: its file with the lowest Sonarr id, the Series
 * in sort-title order. For the start-up check's sample files. */
void bs_catalog_series_sample_paths(sqlite3 *db, bs_ptr_list *paths);

/* ---- Unplayable (ticket 21) ------------------------------------------------- */
/* The one write to catalog.db outside Catalog Sync: Play's result for one
 * file. A mark names the file that failed: its Movie or Episode, the path
 * as the Catalog Source reports it, the Media Share path (after Path
 * Mapping), and the size and dateAdded the catalog has (-1 when unknown).
 * Set records why the file failed (a bs_failure id, core/failure.h, and an
 * optional detail); clear forgets every mark on that Media Share path,
 * whatever size or date it was for. Each returns false and sets *error
 * (free it) on failure; clear sets *cleared when a mark went away. Reads go
 * through Library Rules (bs_library_unplayable). */
typedef struct bs_unplayable_file {
    bool episode;            /* false = a Movie */
    const char *key;         /* the Movie's outside id, or the played Episode's */
    const char *source_path; /* as the Catalog Source reports it */
    const char *path;        /* the Media Share path */
    int64_t size;            /* as the catalog has them; -1 = unknown */
    int64_t date_added_ms;
} bs_unplayable_file;

bool bs_catalog_set_unplayable(sqlite3 *db, const bs_unplayable_file *file, const char *reason, const char *detail,
                               char **error);
bool bs_catalog_clear_unplayable(sqlite3 *db, const char *path, bool *cleared, char **error);
/* Inside a sync's transaction, after the catalog rows are written: deletes the
 * marks of one kind (Episodes, else Movies) that match no current file. */
bool bs_catalog_prune_unplayable(sqlite3 *db, bool episodes, char **error);
/* Once, after the stores open: deletes the marks whose Media Share path is no
 * longer what the [[path_map]] rules give for their source path (the rules
 * changed), so a corrected [[path_map]] starts clean. */
bool bs_catalog_revalidate_unplayable(sqlite3 *db, const bs_path_rule *rules, size_t count, char **error);
/* How many writes on this connection may have changed which files are
 * Unplayable: every set, every clear or prune that deleted a row, a
 * revalidate that deleted one, and a bs_catalog_replace_episodes that
 * changed a Series' Episodes (one may have moved on or off a marked
 * multi-episode file). bs_library_unplayable re-reads its marks only when
 * this moves. */
int64_t bs_catalog_unplayable_writes(sqlite3 *db);

#endif
