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
};

const size_t bs_catalog_migration_count = sizeof bs_catalog_migrations / sizeof bs_catalog_migrations[0];
