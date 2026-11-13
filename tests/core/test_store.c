/* The stores on their own (CD-2, CD-5, CD-19): bs_db_open and bs_db_attach
 * over real SQLite files in a temp folder, without the core. Migrations
 * from an older schema; a catalog.db made by a newer build or damaged is
 * deleted and made again (it is a cache, ADR 9), a state.db is not; other
 * failures leave the file alone; the attached store runs at
 * synchronous=NORMAL. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>

#include "../test.h"
#include "core/log.h"
#include "core/store/db.h"
#include "core/util.h"
#include "harness_os.h"

/* ---- Helpers ------------------------------------------------------------- */

static char *root;

static char *path_in(const char *name) { return bs_path_join(BS_PATH_POSIX, root, name); }

static sqlite3 *open_catalog(const char *path, char **error)
{
    return bs_db_open(path, BS_PATH_POSIX, bs_catalog_migrations, bs_catalog_migration_count, true, error);
}

static sqlite3 *open_state(const char *path, char **error)
{
    return bs_db_open(path, BS_PATH_POSIX, bs_state_migrations, bs_state_migration_count, false, error);
}

static long long query_int(sqlite3 *db, const char *sql)
{
    long long out = -1;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    return out;
}

/* user_version as a plain connection sees it; -1 if it can't be read. */
static long long version_of(const char *path)
{
    sqlite3 *db = NULL;
    long long v = -1;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK)
        v = query_int(db, "PRAGMA user_version");
    sqlite3_close(db);
    return v;
}

static void set_version(const char *path, int version)
{
    sqlite3 *db = NULL;
    CHECK(sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK);
    char *sql = bs_xasprintf("PRAGMA user_version = %d", version);
    CHECK(sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
    free(sql);
    sqlite3_close(db);
}

static void write_file(const char *path, const char *contents, size_t repeat)
{
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f)
        return;
    for (size_t i = 0; i < repeat; i++)
        fputs(contents, f);
    fclose(f);
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char buf[64] = {0};
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return bs_xstrdup(buf);
}

static bool table_exists(sqlite3 *db, const char *schema, const char *table)
{
    char *sql = bs_xasprintf("SELECT count(*) FROM %s.sqlite_master WHERE type = 'table' AND name = '%s'", schema, table);
    bool yes = query_int(db, sql) == 1;
    free(sql);
    return yes;
}

/* Warnings logged while a test runs. */
static char warnings[2048];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self;
    (void)module;
    if (level == BS_LOG_WARN) {
        size_t used = strlen(warnings);
        snprintf(warnings + used, sizeof warnings - used, "%s\n", message);
    }
}

static void begin(void)
{
    root = harness_os_temp_root();
    warnings[0] = 0;
    bs_log_set_sink(capture, NULL);
}

static void end(void)
{
    bs_log_set_sink(NULL, NULL);
    harness_os_remove_tree(root);
    free(root);
    root = NULL;
}

/* ---- Migrations ------------------------------------------------------------ */

static void test_a_new_store_gets_every_migration(void)
{
    begin();
    char *catalog = path_in("catalog.db"), *state = path_in("state.db"), *error = NULL;
    sqlite3 *db = open_catalog(catalog, &error);
    CHECK(db != NULL);
    sqlite3_close(db);
    db = open_state(state, &error);
    CHECK(db != NULL);
    sqlite3_close(db);
    CHECK_INT(version_of(catalog), bs_catalog_migration_count);
    CHECK_INT(version_of(state), bs_state_migration_count);
    free(catalog);
    free(state);
    end();
}

/* A store from an older build (the first two migrations only) is brought
 * up to date and keeps its rows. */
static void test_a_store_from_an_older_schema_is_migrated_and_keeps_its_rows(void)
{
    begin();
    char *state = path_in("state.db"), *error = NULL;
    CHECK(bs_state_migration_count > 2);
    sqlite3 *db = bs_db_open(state, BS_PATH_POSIX, bs_state_migrations, 2, false, &error);
    CHECK(db != NULL);
    CHECK(sqlite3_exec(db, "INSERT INTO movie_arrival (key, has_file, arrival_ms) VALUES ('tmdb:603', 1, 42)", NULL,
                       NULL, NULL) == SQLITE_OK);
    CHECK(!table_exists(db, "main", "watch_state"));
    sqlite3_close(db);
    CHECK_INT(version_of(state), 2);

    db = open_state(state, &error);
    CHECK(db != NULL);
    CHECK_INT(query_int(db, "PRAGMA user_version"), bs_state_migration_count);
    CHECK(table_exists(db, "main", "watch_state"));
    CHECK_INT(query_int(db, "SELECT arrival_ms FROM movie_arrival WHERE key = 'tmdb:603'"), 42);
    sqlite3_close(db);
    CHECK_STR(warnings, "");
    free(state);
    end();
}

/* Catalog migration 6 (D-stalls step 5): the unplayable table is made
 * again with the columns that name the file; marks from before are
 * dropped (each returns the next time its file fails to play). */
static void test_catalog_migration_6_recreates_unplayable(void)
{
    begin();
    char *catalog = path_in("catalog.db"), *error = NULL;
    CHECK(bs_catalog_migration_count >= 6);
    sqlite3 *db = bs_db_open(catalog, BS_PATH_POSIX, bs_catalog_migrations, 5, true, &error);
    CHECK(db != NULL);
    CHECK(sqlite3_exec(db,
                       "INSERT INTO unplayable (path, size, date_added_ms, reason, detail)"
                       " VALUES ('/share/movies/a.mkv', 1000, 5, 'damaged', NULL)",
                       NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    CHECK_INT(version_of(catalog), 5);

    db = open_catalog(catalog, &error);
    CHECK(db != NULL);
    if (db) {
        CHECK_INT(query_int(db, "PRAGMA user_version"), bs_catalog_migration_count); /* 6 when written */
        CHECK_INT(query_int(db, "SELECT count(*) FROM pragma_table_info('unplayable')"), 8);
        CHECK_INT(query_int(db, "SELECT count(*) FROM pragma_table_info('unplayable')"
                                " WHERE name IN ('kind', 'key', 'source_path')"),
                  3);
        CHECK_INT(query_int(db, "SELECT count(*) FROM unplayable"), 0);
        sqlite3_close(db);
    }
    CHECK_STR(warnings, "");
    free(error);
    free(catalog);
    end();
}

/* ---- A newer build's store ------------------------------------------------- */

static void test_a_catalog_from_a_newer_build_is_made_again(void)
{
    begin();
    char *catalog = path_in("catalog.db"), *error = NULL;
    sqlite3 *db = open_catalog(catalog, &error);
    CHECK(db != NULL);
    CHECK(sqlite3_exec(db, "CREATE TABLE from_the_newer_build (x)", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    set_version(catalog, (int)bs_catalog_migration_count + 1);

    db = open_catalog(catalog, &error);
    CHECK(db != NULL);
    CHECK(error == NULL);
    if (db) {
        CHECK_INT(query_int(db, "PRAGMA user_version"), bs_catalog_migration_count);
        CHECK(!table_exists(db, "main", "from_the_newer_build"));
        sqlite3_close(db);
    }
    CHECK_CONTAINS(warnings, "it was made by a newer bigscreen");
    CHECK_CONTAINS(warnings, "makes it again");
    free(error);
    free(catalog);
    end();
}

static void test_a_state_db_from_a_newer_build_is_refused_and_kept(void)
{
    begin();
    char *state = path_in("state.db"), *error = NULL;
    sqlite3 *db = open_state(state, &error);
    CHECK(db != NULL);
    CHECK(sqlite3_exec(db, "INSERT INTO watch_state (key, watched) VALUES ('tmdb:603', 1)", NULL, NULL, NULL) ==
          SQLITE_OK);
    sqlite3_close(db);
    int newer = (int)bs_state_migration_count + 1;
    set_version(state, newer);

    db = open_state(state, &error);
    CHECK(db == NULL);
    CHECK_CONTAINS(error, "it was made by a newer bigscreen");
    CHECK_CONTAINS(error, "install that newer bigscreen again to use it");
    free(error);
    CHECK_INT(version_of(state), newer);
    CHECK_STR(warnings, "");
    free(state);
    end();
}

/* ---- A damaged file ------------------------------------------------------------ */

static void test_a_damaged_catalog_is_deleted_with_its_wal_and_made_again(void)
{
    begin();
    char *catalog = path_in("catalog.db"), *wal = path_in("catalog.db-wal"), *error = NULL;
    write_file(catalog, "this is not a database, it is a damaged file. ", 100);
    write_file(wal, "and neither is this. ", 50);
    sqlite3 *db = open_catalog(catalog, &error);
    CHECK(db != NULL);
    CHECK(error == NULL);
    if (db) {
        CHECK_INT(query_int(db, "PRAGMA user_version"), bs_catalog_migration_count);
        CHECK(table_exists(db, "main", "store_info"));
        sqlite3_close(db);
    }
    CHECK_CONTAINS(warnings, "catalog.db");
    CHECK_CONTAINS(warnings, "makes it again");
    free(error);
    free(catalog);
    free(wal);
    end();
}

static void test_a_damaged_state_db_is_refused_and_kept(void)
{
    begin();
    char *state = path_in("state.db"), *error = NULL;
    write_file(state, "this is not a database, it is a damaged file. ", 100);
    sqlite3 *db = open_state(state, &error);
    CHECK(db == NULL);
    CHECK(error != NULL);
    free(error);
    char *kept = read_file(state);
    CHECK(kept && strncmp(kept, "this is not a database", 22) == 0);
    free(kept);
    CHECK_STR(warnings, "");
    free(state);
    end();
}

/* A failure that is not the file's own (here: the path is a folder) leaves
 * what is there alone. */
static void test_a_catalog_that_cannot_be_opened_is_not_deleted(void)
{
    begin();
    char *folder = path_in("catalog.db"), *inside = path_in("catalog.db/keep.txt"), *error = NULL;
    CHECK(harness_os_real_fs()->make_dirs(NULL, folder, 0700) == 0);
    write_file(inside, "keep me", 1);
    sqlite3 *db = open_catalog(folder, &error);
    CHECK(db == NULL);
    CHECK(error != NULL);
    free(error);
    char *kept = read_file(inside);
    CHECK_STR(kept, "keep me");
    free(kept);
    CHECK_STR(warnings, "");
    free(folder);
    free(inside);
    end();
}

/* ---- The attach (CD-2) ---------------------------------------------------- */

static void test_the_attached_state_db_runs_at_synchronous_normal(void)
{
    begin();
    char *catalog = path_in("catalog.db"), *state = path_in("state.db"), *error = NULL;
    sqlite3 *db = open_state(state, &error);
    CHECK(db != NULL);
    sqlite3_close(db);
    db = open_catalog(catalog, &error);
    CHECK(db != NULL);
    CHECK(bs_db_attach(db, state, "state", &error));
    CHECK(error == NULL);
    CHECK_INT(query_int(db, "PRAGMA main.synchronous"), 1);  /* NORMAL */
    CHECK_INT(query_int(db, "PRAGMA state.synchronous"), 1); /* not 2, FULL */
    CHECK(table_exists(db, "state", "watch_state"));
    sqlite3_close(db);
    free(catalog);
    free(state);
    end();
}

int main(void)
{
    RUN(test_a_new_store_gets_every_migration);
    RUN(test_a_store_from_an_older_schema_is_migrated_and_keeps_its_rows);
    RUN(test_catalog_migration_6_recreates_unplayable);
    RUN(test_a_catalog_from_a_newer_build_is_made_again);
    RUN(test_a_state_db_from_a_newer_build_is_refused_and_kept);
    RUN(test_a_damaged_catalog_is_deleted_with_its_wal_and_made_again);
    RUN(test_a_damaged_state_db_is_refused_and_kept);
    RUN(test_a_catalog_that_cannot_be_opened_is_not_deleted);
    RUN(test_the_attached_state_db_runs_at_synchronous_normal);
    return test_report();
}
