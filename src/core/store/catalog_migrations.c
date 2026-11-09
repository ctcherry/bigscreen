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
};

const size_t bs_catalog_migration_count = sizeof bs_catalog_migrations / sizeof bs_catalog_migrations[0];
