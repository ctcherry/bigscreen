/*
 * state.db schema, as an append-only list. state.db is precious (Watch
 * State, Follow State, Arrival, track choices, preferences) and must
 * survive losing the cache. Append new migrations at the end with the next
 * version; never edit one that has shipped.
 */
#include "core/store/db.h"

const bs_migration bs_state_migrations[] = {
    {1, "initial",
     "CREATE TABLE store_info (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
     "INSERT INTO store_info (key, value) VALUES ('store', 'state')"},
    /* Arrival per Movie, keyed by outside id ('tmdb:603', else 'imdb:tt..').
     * Rows outlive the Movie's removal from Radarr. Times are Unix epoch ms
     * (wall clock). */
    {2, "movie arrival",
     "CREATE TABLE movie_arrival ("
     "  key TEXT PRIMARY KEY,"
     "  has_file INTEGER NOT NULL,"         /* as last seen */
     "  arrival_ms INTEGER,"                /* NULL until first seen with a file */
     "  last_seen_without_file_ms INTEGER"  /* NULL if never seen without one */
     ")"},
};

const size_t bs_state_migration_count = sizeof bs_state_migrations / sizeof bs_state_migrations[0];
