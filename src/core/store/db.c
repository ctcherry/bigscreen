#include "core/store/db.h"

#include <stdlib.h>

#include "core/log.h"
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

static int migrate(sqlite3 *db, const char *path, const bs_migration *migrations, size_t count, char **error)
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
        BS_LOG_I("store", "%s: applied migration %d (%s)", path, m->version, m->name);
    }
    return SQLITE_OK;
}

sqlite3 *bs_db_open(const char *path, const bs_migration *migrations, size_t count, char **error)
{
    sqlite3 *db = NULL;
    *error = NULL;
    int rc = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, NULL);
    if (rc != SQLITE_OK) {
        *error = bs_xstrdup(db ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
        sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 2000);
    if (exec(db, "PRAGMA journal_mode = WAL; PRAGMA foreign_keys = ON; PRAGMA synchronous = NORMAL;", error) !=
            SQLITE_OK ||
        migrate(db, path, migrations, count, error) != SQLITE_OK) {
        sqlite3_close(db);
        return NULL;
    }
    return db;
}
