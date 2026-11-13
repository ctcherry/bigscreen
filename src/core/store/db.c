#include "core/store/db.h"

#include <stdlib.h>

#include "core/log.h"
#include "core/tunables.h"
#include "core/util.h"

static int exec(sqlite3 *db, const char *sql, char **error)
{
    char *msg = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &msg);
    if (rc != SQLITE_OK) {
        *error = bs_xstrdup(msg ? msg : sqlite3_errstr(rc));
        sqlite3_free(msg);
    }
    return rc;
}

static int user_version(sqlite3 *db)
{
    sqlite3_stmt *st;
    int version = -1;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW)
            version = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    return version;
}

static int migrate(sqlite3 *db, const char *shown, const bs_migration *migrations, size_t count, char **error)
{
    int current = user_version(db);
    if (current < 0) {
        *error = bs_xasprintf("can't read the schema version: %s", sqlite3_errmsg(db));
        return SQLITE_ERROR;
    }
    if ((size_t)current > count) {
        *error = bs_xasprintf("it was made by a newer bigscreen (schema %d, this one knows %zu)", current, count);
        return SQLITE_ERROR;
    }
    for (size_t i = (size_t)current; i < count; i++) {
        const bs_migration *m = &migrations[i];
        if (m->version != (int)i + 1) {
            *error = bs_xasprintf("migration list is out of order at %s", m->name);
            return SQLITE_ERROR;
        }
        char *sql = bs_xasprintf("BEGIN;\n%s;\nPRAGMA user_version = %d;\nCOMMIT;", m->sql, m->version);
        int rc = exec(db, sql, error);
        free(sql);
        if (rc != SQLITE_OK) {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            char *detail = *error;
            *error = bs_xasprintf("migration %d (%s) failed: %s", m->version, m->name, detail);
            free(detail);
            return rc;
        }
        BS_LOG_I("store", "%s: applied migration %d (%s)", shown, m->version, m->name);
    }
    return SQLITE_OK;
}

/* Reads straight from a memory map instead of a read call per page: Home's
 * first build reads a few MB of the catalog, and on Windows each read is a
 * system call (cold start, ticket 27). Best effort; 256 MB is address
 * space, not memory. */
static void set_mmap(sqlite3 *db, const char *schema)
{
    char *sql = bs_xasprintf("PRAGMA %s.mmap_size = %d", schema, BS_DB_MMAP_BYTES);
    sqlite3_exec(db, sql, NULL, NULL, NULL);
    free(sql);
}

sqlite3 *bs_db_open(const char *path, bs_path_style style, const bs_migration *migrations, size_t count,
                    char **error)
{
    sqlite3 *db = NULL;
    *error = NULL;
    int rc = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, NULL);
    if (rc != SQLITE_OK) {
        *error = bs_xstrdup(db ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
        sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, BS_DB_BUSY_TIMEOUT_MS);
    char *shown = bs_path_display(style, path);
    bool ok = exec(db, "PRAGMA journal_mode = WAL; PRAGMA foreign_keys = ON; PRAGMA synchronous = NORMAL;", error) ==
                  SQLITE_OK &&
              migrate(db, shown, migrations, count, error) == SQLITE_OK;
    free(shown);
    if (!ok) {
        sqlite3_close(db);
        return NULL;
    }
    set_mmap(db, "main");
    return db;
}

bool bs_db_attach(sqlite3 *db, const char *path, const char *name, char **error)
{
    *error = NULL;
    sqlite3_stmt *st;
    int rc = sqlite3_prepare_v2(db, "ATTACH DATABASE ?1 AS ?2", -1, &st, NULL);
    if (rc == SQLITE_OK) {
        sqlite3_bind_text(st, 1, path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, name, -1, SQLITE_TRANSIENT);
        rc = sqlite3_step(st);
        sqlite3_finalize(st);
    }
    if (rc != SQLITE_DONE && rc != SQLITE_OK) {
        *error = bs_xasprintf("can't attach %s: %s", path, sqlite3_errmsg(db));
        return false;
    }
    set_mmap(db, name);
    return true;
}

bool bs_db_begin(sqlite3 *db, char **error)
{
    *error = NULL;
    return exec(db, "BEGIN IMMEDIATE", error) == SQLITE_OK;
}

bool bs_db_commit(sqlite3 *db, char **error)
{
    *error = NULL;
    return exec(db, "COMMIT", error) == SQLITE_OK;
}

void bs_db_rollback(sqlite3 *db)
{
    if (!sqlite3_get_autocommit(db))
        sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
}

int bs_db_bind_text(sqlite3_stmt *st, int index, const char *text)
{
    return text ? sqlite3_bind_text(st, index, text, -1, SQLITE_TRANSIENT) : sqlite3_bind_null(st, index);
}

char *bs_db_column_dup(sqlite3_stmt *st, int col)
{
    const unsigned char *text = sqlite3_column_text(st, col);
    return text ? bs_xstrdup((const char *)text) : NULL;
}
