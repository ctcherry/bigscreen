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

#include <stdbool.h>
#include <stddef.h>

#include <sqlite3.h>

#include "core/util.h"

typedef struct bs_migration {
    int version; /* 1, 2, 3, ... in order, no gaps */
    const char *name;
    const char *sql;
} bs_migration;

extern const bs_migration bs_catalog_migrations[];
extern const size_t bs_catalog_migration_count;
extern const bs_migration bs_state_migrations[];
extern const size_t bs_state_migration_count;

/* Opens (creating if needed) in WAL mode at synchronous=NORMAL and applies
 * pending migrations, each in its own transaction, logging each with the
 * path in `style`. A `rebuildable` store (catalog.db, a cache: ADR 9) that
 * is damaged or was made by a newer build is deleted with its -wal and
 * -shm, logged at warn, and opened again once; any other failure
 * (permissions, a full disk, a lock) leaves the file alone. On failure
 * returns NULL and sets *error (free it). */
sqlite3 *bs_db_open(const char *path, bs_path_style style, const bs_migration *migrations, size_t count,
                    bool rebuildable, char **error);

/* ATTACHes another database file under `name`. The core attaches state.db
 * to its catalog.db connection as "state", so Library Rules can join the
 * two and a sync can write both in one transaction. Table names must
 * therefore be unique across the two stores (store_info aside), and code
 * refers to them unqualified. The attached store runs at synchronous=NORMAL
 * too. Returns false and sets *error on failure. */
bool bs_db_attach(sqlite3 *db, const char *path, const char *name, char **error);

/* BEGIN IMMEDIATE / COMMIT / ROLLBACK. begin and commit return false and
 * set *error (free it) on failure. */
bool bs_db_begin(sqlite3 *db, char **error);
bool bs_db_commit(sqlite3 *db, char **error);
void bs_db_rollback(sqlite3 *db);

/* Binds a C string, or NULL as SQL NULL. */
int bs_db_bind_text(sqlite3_stmt *st, int index, const char *text);
/* A column as a fresh copy, or NULL for SQL NULL. */
char *bs_db_column_dup(sqlite3_stmt *st, int col);

#endif
