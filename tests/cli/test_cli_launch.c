/* A plain launch opens the window; the CLI tests have no display, so it
 * must fail cleanly with a sentence. --sync-once fills the catalog headless. */
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../test.h"
#include "sources_fixture.h"

/* The names in a directory, one per line. */
static char *list_dir(const char *dir)
{
    char *out = bs_xstrdup("");
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        char *more = bs_xasprintf("%s%s\n", out, e->d_name);
        free(out);
        out = more;
    }
    if (d)
        closedir(d);
    return out;
}

static void test_a_launch_without_a_display_fails_with_a_sentence(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *toml = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "bigscreen couldn't open its window");
    /* Without a window nothing runs the loop, so the startup sync never
     * started: nothing reached Radarr's /movie. */
    char *requests = cli_source_requests(f.radarr);
    CHECK_NOT_CONTAINS(requests ? requests : "", "/api/v3/movie");
    free(requests);
    cli_result_free(&r);
    free(toml);
    sources_fixture_free(&f);
}

/* A launch that can't browse still opens the window (its Error page lists
 * the problems); the sentences also reach the terminal, and with no display
 * it ends at exit 1 as before. */
static void test_a_bad_config_tries_the_window_and_prints_its_sentences(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "sonarr.api_key is missing.");
    CHECK_CONTAINS(r.out, "bigscreen couldn't open its window");
    cli_result_free(&r);
    cli_env_free(env);
}

/* The Media Share's [[path_map]] folders are checked beside the window
 * (ticket 27); a missing one still reaches the terminal, even when the
 * window fails first. */
static void test_a_missing_share_folder_still_prints_its_sentence(void)
{
    cli_env *env = cli_env_new();
    char *missing = bs_path_join(cli_path_style(), env->root, "share/nope");
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"
                              "[radarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"
                              "[[path_map]]\nfrom = \"/data\"\nto = \"%s\"\n",
                              missing);
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "doesn't exist. Check that the Media Share is mounted, or fix the path.");
    CHECK_CONTAINS(r.out, "bigscreen couldn't open its window");
    cli_result_free(&r);
    free(toml);
    free(missing);
    cli_env_free(env);
}

/* The harness's "no display" switch (on by default on Windows, where there
 * is always a display): SDL's dummy driver has no OpenGL, so the window
 * fails the same way. */
static void test_the_dummy_video_driver_also_means_no_window(void)
{
    cli_env *env = cli_env_new();
    env->no_display = true;
    cli_env_write_config(env, "[sonarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"
                              "[radarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n",
                         0600);
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "bigscreen couldn't open its window");
    /* SDL itself started (on the dummy driver); only the window failed. */
    CHECK_NOT_CONTAINS(r.out, "Start it from a desktop session.");
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_sync_once_fills_the_catalog_without_a_window(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *toml = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--sync-once", NULL);
    CHECK_INT(r.exit_code, 0);
    char *requests = cli_source_requests(f.radarr);
    CHECK_CONTAINS(requests ? requests : "", "GET /api/v3/movie key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    free(requests);
    char *db = bs_path_join(cli_path_style(), f.env->cache_dir, "catalog.db");
    CHECK(access(db, R_OK) == 0);
    free(db);
    cli_result_free(&r);
    free(toml);
    sources_fixture_free(&f);
}

/* The Artwork Pipeline end to end: originals through /api/v3/mediacover
 * with the key, variants written under the XDG cache dir, and a failed
 * download (fanart here) only logged. */
static void test_sync_once_fetches_art_into_the_cache(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    cli_source_route(f.radarr, "/api/v3/movie", 200,
                     "[{\"id\":2,\"tmdbId\":438631,\"title\":\"Dune\",\"hasFile\":true,"
                     "\"movieFile\":{\"path\":\"/movies/Dune (2021)/Dune (2021).mkv\"},\"images\":["
                     "{\"coverType\":\"poster\",\"url\":\"/MediaCover/2/poster.jpg?lastWrite=5\"},"
                     "{\"coverType\":\"fanart\",\"url\":\"/MediaCover/2/fanart.jpg?lastWrite=6\"},"
                     "{\"coverType\":\"clearlogo\",\"url\":\"/MediaCover/2/clearlogo.png?lastWrite=7\"}]}]");
    char *poster = bs_path_join(cli_path_style(), getenv("FIXTURE_ART_DIR"), "poster-1.jpg");
    char *logo = bs_path_join(cli_path_style(), getenv("FIXTURE_ART_DIR"), "clearlogo-0.png");
    cli_source_route_file(f.radarr, "/api/v3/mediacover/2/poster.jpg", 200, poster);
    cli_source_route_file(f.radarr, "/api/v3/mediacover/2/clearlogo.png", 200, logo);
    char *toml = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--sync-once", NULL);
    CHECK_INT(r.exit_code, 0);
    char *requests = cli_source_requests(f.radarr);
    CHECK_CONTAINS(requests ? requests : "", "GET /api/v3/mediacover/2/poster.jpg key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    CHECK_CONTAINS(requests ? requests : "", "GET /api/v3/mediacover/2/fanart.jpg key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    CHECK_CONTAINS(requests ? requests : "", "GET /api/v3/mediacover/2/clearlogo.png key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    CHECK_NOT_CONTAINS(requests ? requests : "", "/MediaCover/");
    free(requests);
    char *art = bs_path_join(cli_path_style(), f.env->cache_dir, "art");
    char *listing = list_dir(art);
    CHECK_CONTAINS(listing, "radarr_2_poster_5-");
    CHECK_CONTAINS(listing, ".card.jpg");
    CHECK_CONTAINS(listing, "radarr_2_clearlogo_7-");
    CHECK_CONTAINS(listing, ".logo.png");
    CHECK_NOT_CONTAINS(listing, "fanart");
    free(listing);
    CHECK_CONTAINS(r.err, "couldn't fetch radarr:2:fanart:6: HTTP 404");
    CHECK_CONTAINS(r.err, "cache now 2 files");
    free(art);
    free(poster);
    free(logo);
    cli_result_free(&r);
    free(toml);
    sources_fixture_free(&f);
}

/* Codex PX-7: a Catalog Source that refuses the key (401 from the fake for
 * a wrong X-Api-Key) fails --sync-once, with the reason. */
static void test_sync_once_fails_when_a_source_refuses_the_key(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *toml = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "ffffffffffffffffffffffffffffffff");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--sync-once", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "--sync-once: the catalog sync failed: Radarr: ");
    CHECK_CONTAINS(r.err, "--sync-once: the catalog sync failed");
    CHECK_NOT_CONTAINS(r.err, "catalog and art synced");
    cli_result_free(&r);
    free(toml);
    sources_fixture_free(&f);
}

/* Codex PX-7: a 500 from Sonarr's Series list fails it too. */
static void test_sync_once_fails_on_a_server_error(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    cli_source_route(f.sonarr, "/api/v3/series", 500, "{\"message\":\"boom\"}");
    char *toml = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--sync-once", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "--sync-once: the catalog sync failed: Sonarr: ");
    cli_result_free(&r);
    free(toml);
    sources_fixture_free(&f);
}

/* Codex PX-7: catalog.db can't open (a folder holds its name), so the core
 * is the Error page: --sync-once fails and says so. */
static void test_sync_once_fails_when_the_store_cannot_open(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *rel = bs_xasprintf("%s/catalog.db", f.env->cache_dir + strlen(f.env->root) + 1);
    free(cli_env_mkdir(f.env, rel));
    char *toml = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--sync-once", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "--sync-once: the catalog sync failed: the stores didn't open");
    CHECK_NOT_CONTAINS(r.err, "catalog and art synced");
    cli_result_free(&r);
    free(rel);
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
    RUN(test_a_bad_config_tries_the_window_and_prints_its_sentences);
    RUN(test_the_dummy_video_driver_also_means_no_window);
    RUN(test_a_missing_share_folder_still_prints_its_sentence);
    RUN(test_sync_once_fills_the_catalog_without_a_window);
    RUN(test_sync_once_fetches_art_into_the_cache);
    RUN(test_sync_once_fails_when_a_source_refuses_the_key);
    RUN(test_sync_once_fails_on_a_server_error);
    RUN(test_sync_once_fails_when_the_store_cannot_open);
    RUN(test_sync_once_is_not_for_check_or_paths);
    return test_report();
}
