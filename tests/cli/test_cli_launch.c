/* A plain launch opens the window; the CLI tests have no display, so it
 * must fail cleanly with a sentence. --sync-once fills the catalog headless. */
#include <stdlib.h>
#include <unistd.h>

#include "../test.h"
#include "sources_fixture.h"

static void test_a_launch_without_a_display_fails_with_a_sentence(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *toml = sources_fixture_sections(&f, "sonarr-key", "radarr-key");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "bigscreen couldn't open its window");
    /* The window's loop never fetches synchronously (ticket 05 makes HTTP
     * asynchronous), so nothing reached Radarr's /movie. */
    char *requests = cli_source_requests(f.radarr);
    CHECK_NOT_CONTAINS(requests ? requests : "", "/api/v3/movie");
    free(requests);
    cli_result_free(&r);
    free(toml);
    sources_fixture_free(&f);
}

static void test_sync_once_fills_the_catalog_without_a_window(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *toml = sources_fixture_sections(&f, "sonarr-key", "radarr-key");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--sync-once", NULL);
    CHECK_INT(r.exit_code, 0);
    char *requests = cli_source_requests(f.radarr);
    CHECK_CONTAINS(requests ? requests : "", "GET /api/v3/movie key=radarr-key");
    free(requests);
    char *db = bs_path_join(f.env->cache_home, "bigscreen/catalog.db");
    CHECK(access(db, R_OK) == 0);
    free(db);
    cli_result_free(&r);
    free(toml);
    sources_fixture_free(&f);
}

static void test_sync_once_is_not_for_check_or_paths(void)
{
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, "--check", "--sync-once", NULL);
    CHECK_INT(r.exit_code, 2);
    CHECK_CONTAINS(r.err, "--sync-once can't be used with paths or --check");
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_a_launch_without_a_display_fails_with_a_sentence);
    RUN(test_sync_once_fills_the_catalog_without_a_window);
    RUN(test_sync_once_is_not_for_check_or_paths);
    return test_report();
}
