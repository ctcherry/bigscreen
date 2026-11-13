/*
 * catalog.db schema, as an append-only list. catalog.db lives in the cache
 * dir and can always be rebuilt from the Catalog Sources.
 * Append new migrations at the end with the next version; never edit one
 * that has shipped.
 */
#include "core/store/db.h"

const bs_migration bs_catalog_migrations[] = {
    {1, "initial",
     "CREATE TABLE store_info (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
     "INSERT INTO store_info (key, value) VALUES ('store', 'catalog')"},
    /* Movies from Radarr, one row per Movie, keyed by outside id. Times are
     * Unix epoch ms; JSON arrays are text. */
    {2, "movies",
     "CREATE TABLE movie ("
     "  key TEXT PRIMARY KEY,"            /* 'tmdb:603' or 'imdb:tt0133093' */
     "  radarr_id INTEGER NOT NULL,"
     "  tmdb_id INTEGER,"
     "  imdb_id TEXT,"
     "  title TEXT NOT NULL,"
     "  sort_title TEXT NOT NULL,"
     "  original_title TEXT,"
     "  alternate_titles TEXT NOT NULL DEFAULT '[]',"
     "  year INTEGER,"
     "  overview TEXT,"
     "  runtime_min INTEGER,"
     "  rating REAL,"                     /* IMDb, else TMDB; NULL = none */
     "  genres TEXT NOT NULL DEFAULT '[]',"
     "  certification TEXT,"
     "  monitored INTEGER NOT NULL,"
     "  has_file INTEGER NOT NULL,"
     "  file_path TEXT,"                  /* as Radarr reports it */
     "  file_size INTEGER,"
     "  file_date_added_ms INTEGER,"
     "  poster_token TEXT,"               /* NULL = no such image */
     "  fanart_token TEXT,"
     "  clearlogo_token TEXT,"
     "  raw_json TEXT NOT NULL"
     ");"
     "CREATE INDEX movie_library ON movie (has_file, sort_title COLLATE NOCASE)"},
    /* Series, their Episodes and the files those are on, from Sonarr. Keys
     * are outside ids ('tvdb:81189'; Episodes 'tvdb:81189:ep:349232', else
     * 'tvdb:81189:s01e02'). Episodes sharing an episode_file_id are one
     * multi-episode file. `stats` is what the light sync compares to decide
     * whether a Series' Episodes need fetching again. */
    {3, "series",
     "CREATE TABLE series ("
     "  key TEXT PRIMARY KEY,"
     "  sonarr_id INTEGER NOT NULL,"
     "  tvdb_id INTEGER NOT NULL,"
     "  title TEXT NOT NULL,"
     "  sort_title TEXT NOT NULL,"
     "  alternate_titles TEXT NOT NULL DEFAULT '[]',"
     "  year INTEGER,"
     "  overview TEXT,"
     "  runtime_min INTEGER,"
     "  rating REAL,"                     /* Sonarr's; NULL = none */
     "  genres TEXT NOT NULL DEFAULT '[]',"
     "  certification TEXT,"
     "  network TEXT,"
     "  status TEXT,"
     "  monitored INTEGER NOT NULL,"
     "  stats TEXT,"                      /* NULL = Episodes never fetched */
     "  poster_token TEXT,"               /* NULL = no such image */
     "  fanart_token TEXT,"
     "  clearlogo_token TEXT,"
     "  raw_json TEXT NOT NULL"
     ");"
     "CREATE TABLE episode ("
     "  key TEXT PRIMARY KEY,"
     "  series_key TEXT NOT NULL,"
     "  sonarr_id INTEGER NOT NULL,"
     "  tvdb_id INTEGER,"
     "  season INTEGER NOT NULL,"         /* 0 = specials */
     "  number INTEGER NOT NULL,"
     "  title TEXT,"
     "  air_date TEXT,"                   /* '2025-01-10', the network's date */
     "  air_ms INTEGER,"                  /* airDateUtc; NULL = unknown */
     "  runtime_min INTEGER,"
     "  overview TEXT,"
     "  monitored INTEGER NOT NULL,"
     "  episode_file_id INTEGER,"         /* NULL = no file */
     "  raw_json TEXT NOT NULL"
     ");"
     "CREATE INDEX episode_series ON episode (series_key, season, number);"
     "CREATE TABLE episode_file ("
     "  sonarr_id INTEGER PRIMARY KEY,"
     "  series_key TEXT NOT NULL,"
     "  path TEXT,"                       /* as Sonarr reports it */
     "  size INTEGER,"
     "  date_added_ms INTEGER,"
     "  raw_json TEXT NOT NULL"
     ");"
     "CREATE INDEX episode_file_series ON episode_file (series_key)"},
    /* Unplayable (ticket 21): why a file failed to play, tied to the file
     * as it was, so an upgraded file (new size or dateAdded, usually a new
     * path) starts clean. `path` is the Media Share path (after Path
     * Mapping); size and date_added_ms are -1 when the source gave none.
     * `reason` is a bs_failure id (core/failure.h); `detail` the codec for
     * cant_decode, else NULL. */
    {4, "unplayable",
     "CREATE TABLE unplayable ("
     "  path TEXT NOT NULL,"
     "  size INTEGER NOT NULL,"
     "  date_added_ms INTEGER NOT NULL,"
     "  reason TEXT NOT NULL,"
     "  detail TEXT,"
     "  PRIMARY KEY (path, size, date_added_ms)"
     ")"},
    /* Cold start (ticket 27): Home reads every Series' Episode list, and
     * the Series lists ask about each Series' Episodes. An index holding
     * every column those read answers them without visiting the table
     * (whose rows carry the raw JSON). It replaces episode_series, which
     * is its prefix. */
    {5, "episode list index",
     "CREATE INDEX episode_list ON episode"
     "  (series_key, season, number, key, title, air_date, air_ms, runtime_min, episode_file_id);"
     "DROP INDEX episode_series"},
    /* Unplayable marks name their Movie or Episode and the file as the Catalog
     * Source reports it, so the lookup starts from the marks (never maps every
     * file's path) and a sync can prune marks that match no current file.
     * Marks from before are dropped: each returns the next time its file fails. */
    {6, "unplayable marks name their file",
     "DROP TABLE unplayable;"
     "CREATE TABLE unplayable ("
     "  path TEXT NOT NULL,"            /* the Media Share path (after Path Mapping) */
     "  size INTEGER NOT NULL,"         /* -1 = the source gave none */
     "  date_added_ms INTEGER NOT NULL,"
     "  reason TEXT NOT NULL,"          /* a bs_failure id */
     "  detail TEXT,"
     "  kind TEXT NOT NULL CHECK (kind IN ('movie', 'episode')),"
     "  key TEXT NOT NULL,"             /* the Movie's outside id, or the played Episode's */
     "  source_path TEXT NOT NULL,"     /* as Radarr or Sonarr reports it */
     "  PRIMARY KEY (path, size, date_added_ms)"
     ")"},
};

const size_t bs_catalog_migration_count = sizeof bs_catalog_migrations / sizeof bs_catalog_migrations[0];
