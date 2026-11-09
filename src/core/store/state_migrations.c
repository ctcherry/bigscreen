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
};

const size_t bs_state_migration_count = sizeof bs_state_migrations / sizeof bs_state_migrations[0];
