/*
 * SQLite stores. Both open in WAL mode and are brought up to date by an
 * ordered, append-only migration list:
 *
 *   catalog.db  src/core/store/catalog_migrations.c  (cache: rebuildable)
 *   state.db    src/core/store/state_migrations.c    (data: precious)
 *
 * To change a schema, append a migration with the next version number.
 * Never edit or reorder a migration that has shipped. PRAGMA user_version
 * records the last one applied.
 */
#ifndef BS_DB_H
#define BS_DB_H

#include <stddef.h>

#include <sqlite3.h>

typedef struct bs_migration {
    int version; /* 1, 2, 3, ... in order, no gaps */
    const char *name;
    const char *sql;
} bs_migration;

extern const bs_migration bs_catalog_migrations[];
extern const size_t bs_catalog_migration_count;
extern const bs_migration bs_state_migrations[];
extern const size_t bs_state_migration_count;

/* Opens (creating if needed) in WAL mode and applies pending migrations,
 * each in its own transaction. On failure returns NULL and sets *error
 * (free it). */
sqlite3 *bs_db_open(const char *path, const bs_migration *migrations, size_t count, char **error);

#endif
