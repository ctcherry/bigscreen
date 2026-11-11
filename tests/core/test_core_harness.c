/* The core seam itself: the core starts over all six fakes, with real
 * catalog.db/state.db in WAL mode on temp dirs. */
#include <errno.h>
#include <sqlite3.h>
#include <stdlib.h>

#include "../test.h"
#include "harness.h"

static char *pragma_text(const char *path, const char *pragma)
{
    sqlite3 *db;
    char *out = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
        sqlite3_stmt *st;
        char *sql = bs_xasprintf("PRAGMA %s", pragma);
        if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
            if (sqlite3_step(st) == SQLITE_ROW)
                out = bs_xstrdup((const char *)sqlite3_column_text(st, 0));
            sqlite3_finalize(st);
        }
        free(sql);
    }
    sqlite3_close(db);
    return out;
}

static void expect_store(const char *path)
{
    char *mode = pragma_text(path, "journal_mode");
    CHECK_STR(mode, "wal");
    free(mode);
    char *version = pragma_text(path, "user_version");
    CHECK(version && atoi(version) >= 1);
    free(version);
}

static void test_core_starts_over_fakes_with_wal_stores(void)
{
    test_env *env = test_env_new();
    CHECK(test_env_start(env) != NULL);
    char *catalog = bs_dirs_catalog_db(&env->dirs);
    char *state = bs_dirs_state_db(&env->dirs);
    expect_store(catalog);
    expect_store(state);
    free(catalog);
    free(state);
    test_env_free(env);
}

static void test_core_restarts_over_existing_stores(void)
{
    test_env *env = test_env_new();
    CHECK(test_env_start(env) != NULL);
    test_env_stop(env);
    CHECK(test_env_start(env) != NULL);
    test_env_free(env);
}

/* Windows ticket 33: the config's [ui] accent reaches the UI through the
 * Screen Model; with no config (the Error page) it is the amber. */
static void test_the_model_carries_the_accent(void)
{
    test_env *env = test_env_new();
    const bs_screen_model *m = bs_core_model(test_env_start(env));
    CHECK(m->accent.r == 1.0f && m->accent.g == 0.74f && m->accent.b == 0.36f);
    test_env_free(env);

    env = test_env_new();
    char *toml = bs_xasprintf("%s[ui]\naccent = \"#4060E0\"\n", test_minimal_config);
    test_env_load_config(env, toml);
    m = bs_core_model(test_env_start(env));
    CHECK(m->accent.r == 0x40 / 255.0f && m->accent.g == 0x60 / 255.0f && m->accent.b == 0xE0 / 255.0f);
    free(toml);
    test_env_free(env);

    env = test_env_new();
    test_env_write(env, "config/bigscreen/config.toml", "[ui]\naccent = \"#4060E0\"\n", 0600);
    m = bs_core_model(test_env_launch(env));
    CHECK(m->accent.r == 1.0f && m->accent.g == 0.74f && m->accent.b == 0.36f);
    test_env_free(env);
}

static void test_core_rebuilds_a_deleted_catalog(void)
{
    test_env *env = test_env_new();
    CHECK(test_env_start(env) != NULL);
    test_env_stop(env);
    char *catalog = bs_dirs_catalog_db(&env->dirs);
    remove(catalog);
    CHECK(test_env_start(env) != NULL);
    expect_store(catalog);
    free(catalog);
    test_env_free(env);
}

static void test_core_reports_an_unwritable_data_dir(void)
{
    test_env *env = test_env_new();
    test_env_load_config(env, test_minimal_config);
    fake_fs_fail(&env->fs, env->dirs.data, EACCES);
    bs_diags diags = {0};
    bs_core *core = bs_core_open(
        &(bs_core_init){.config = env->config_result->config, .ports = &env->ports, .dirs = &env->dirs}, &diags);
    CHECK(core == NULL);
    CHECK_INT(bs_diags_count(&diags, BS_ERROR), 1);
    if (diags.count) {
        CHECK_CONTAINS(diags.items[0].message, env->dirs.data);
        CHECK_CONTAINS(diags.items[0].message, "Permission denied");
    }
    bs_diags_clear(&diags);
    test_env_free(env);
}

/* The startup light sync is due at once; after it nothing is scheduled
 * (quick checks arrive with ticket 17). */
/* Idle, the core sleeps until the next quick check (15 minutes by default,
 * ticket 17): nothing else is due. */
static void test_core_sleeps_until_the_next_quick_check_when_idle(void)
{
    test_env *env = test_env_new();
    fake_radarr_serve_movies(&env->http, NULL, 0); /* a sync that works (a failing one raises a Notice's toast) */
    bs_core *core = test_env_start(env);
    int64_t started = env->clock.monotonic_ms;
    CHECK_INT(bs_core_next_deadline_ms(core), started);
    CHECK_INT(bs_core_model(core)->next_deadline_ms, started);
    bs_core_tick(core);
    CHECK_INT(bs_core_next_deadline_ms(core), started + 15 * 60000);
    CHECK_INT(bs_core_model(core)->next_deadline_ms, started + 15 * 60000);
    fake_clock_advance(&env->clock, 60000);
    bs_core_tick(core);
    CHECK_INT(bs_core_next_deadline_ms(core), started + 15 * 60000);
    test_env_free(env);
}

int main(void)
{
    RUN(test_core_starts_over_fakes_with_wal_stores);
    RUN(test_core_restarts_over_existing_stores);
    RUN(test_core_rebuilds_a_deleted_catalog);
    RUN(test_the_model_carries_the_accent);
    RUN(test_core_reports_an_unwritable_data_dir);
    RUN(test_core_sleeps_until_the_next_quick_check_when_idle);
    return test_report();
}
