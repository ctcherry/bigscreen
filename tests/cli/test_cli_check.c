/* `bigscreen --check`: the blocking tier, printed, with the exit code. */
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../test.h"
#include "cli_harness.h"

/* A fake Sonarr and Radarr that answer with one root folder each and no
 * files yet, so the non-blocking tier passes; returns their config. */
static char *sources(cli_env *env)
{
    cli_source *sonarr = cli_source_start(env, "s");
    cli_source *radarr = cli_source_start(env, "r");
    cli_source_route(sonarr, "/api/v3/system/status", 200, "{\"appName\":\"Sonarr\",\"version\":\"4.0.20\"}");
    cli_source_route(radarr, "/api/v3/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6.4.4\"}");
    cli_source_route(sonarr, "/api/v3/rootfolder", 200, "[{\"path\":\"/data/tv\"}]");
    cli_source_route(radarr, "/api/v3/rootfolder", 200, "[{\"path\":\"/data/movies\"}]");
    cli_source_route(sonarr, "/api/v3/series", 200, "[]");
    cli_source_route(radarr, "/api/v3/movie", 200, "[]");
    return bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"s\"\n[radarr]\nurl = \"%s\"\napi_key = \"r\"\n",
                        cli_source_url(sonarr), cli_source_url(radarr));
}

/* A config whose path_map points at real dirs under the env. */
static char *config_with_share(cli_env *env, const char *extra)
{
    char *tv = cli_env_mkdir(env, "share/tv");
    char *movies = cli_env_mkdir(env, "share/movies");
    char *src = sources(env);
    char *toml = bs_xasprintf("%s%s"
                              "[[path_map]]\nfrom = \"/data/tv\"\nto = \"%s\"\nsource = \"sonarr\"\n"
                              "[[path_map]]\nfrom = \"/data/movies\"\nto = \"%s\"\nsource = \"radarr\"\n",
                              extra, src, tv, movies);
    free(src);
    free(tv);
    free(movies);
    return toml;
}

static void test_good_config_passes(void)
{
    cli_env *env = cli_env_new();
    char *toml = config_with_share(env, "");
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "✓ The config file ~/.config/bigscreen/config.toml is valid.");
    CHECK_CONTAINS(r.out, "✓ [[path_map]] rule 1 to \"");
    CHECK_CONTAINS(r.out, "share/tv\" exists.");
    CHECK_CONTAINS(r.out, "✓ [[path_map]] rule 2 to \"");
    CHECK_CONTAINS(r.out, "✓ The cache folder ~/.cache/bigscreen is writable.");
    CHECK_CONTAINS(r.out, "✓ The data folder ~/.local/share/bigscreen is writable.");
    CHECK_CONTAINS(r.out, "✓ The state and log folder ~/.local/state/bigscreen is writable.");
    CHECK_CONTAINS(r.out, "Startup checks passed.");
    CHECK_NOT_CONTAINS(r.out, "✗");
    free(toml);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_missing_to_fails(void)
{
    cli_env *env = cli_env_new();
    char *missing = bs_path_join(BS_PATH_POSIX, env->root, "share/nope");
    char *src = sources(env);
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/data\"\nto = \"%s\"\n", src, missing);
    free(src);
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    char *expected = bs_xasprintf("✗ [[path_map]] rule 1 to \"%s\" doesn't exist. Check that the Media Share is mounted, or fix the path.", missing);
    CHECK_CONTAINS(r.out, expected);
    CHECK_CONTAINS(r.out, "Startup checks failed: 1 problem.");
    free(expected);
    free(toml);
    free(missing);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_to_that_is_a_file_fails(void)
{
    cli_env *env = cli_env_new();
    char *file = cli_env_write(env, "share/file.mkv", "x", 0644);
    char *src = sources(env);
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/data\"\nto = \"%s\"\n", src, file);
    free(src);
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "is a file, not a folder.");
    free(toml);
    free(file);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_warnings_alone_pass(void)
{
    cli_env *env = cli_env_new();
    char *toml = config_with_share(env, "colour = \"amber\"\n");
    cli_env_write_config(env, toml, 0644);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "! Unknown key colour is ignored. Check its spelling against the template. (line 1)");
    CHECK_CONTAINS(r.out, "! The config file ");
    CHECK_CONTAINS(r.out, "is readable by other users, who can see your API keys. Run chmod 600 ");
    CHECK_CONTAINS(r.out, "Startup checks passed with 2 warnings.");
    free(toml);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_every_config_problem_is_listed(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env,
                         "watched_threshold = 120\nquick_check_interval = \"30s\"\nlog_level = \"loud\"\n"
                         "[sonarr]\nurl = \"nas:8989\"\napi_key = \"s\"\n"
                         "[radarr]\nurl = \"http://nas:7878\"\n",
                         0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ watched_threshold is 120 but must be between 50 and 100.");
    CHECK_CONTAINS(r.out, "✗ quick_check_interval is \"30s\" but must be between 1m and 1d.");
    CHECK_CONTAINS(r.out, "✗ log_level \"loud\" isn't a log level.");
    CHECK_CONTAINS(r.out, "✗ sonarr.url \"nas:8989\" must start with http:// or https://.");
    CHECK_CONTAINS(r.out, "✗ radarr.api_key is missing.");
    CHECK_CONTAINS(r.out, "Startup checks failed: 5 problems.");
    /* The dirs are still checked when the config is bad. */
    CHECK_CONTAINS(r.out, "✓ The cache folder");
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_toml_syntax_error_fails(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, "[sonarr\n", 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "isn't valid TOML");
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_unwritable_cache_dir_fails(void)
{
    if (geteuid() == 0)
        return; /* root can write anywhere */
    cli_env *env = cli_env_new();
    char *toml = config_with_share(env, "");
    cli_env_write_config(env, toml, 0600);
    char *cache = cli_env_mkdir(env, "home/.cache/bigscreen");
    chmod(cache, 0500);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ bigscreen can't write to its cache folder ~/.cache/bigscreen (Permission denied). Check that folder's permissions.");
    free(cache);
    free(toml);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_config_flag_is_honoured(void)
{
    cli_env *env = cli_env_new();
    char *toml = config_with_share(env, "");
    char *path = cli_env_write(env, "elsewhere/bigscreen.toml", toml, 0600);
    cli_env_write_config(env, "this is not toml", 0600);
    cli_result r = cli_run(env, "--check", "--config", path, NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "elsewhere/bigscreen.toml is valid.");
    cli_result_free(&r);
    r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    cli_result_free(&r);
    char *eq = bs_xasprintf("--config=%s", path);
    r = cli_run(env, eq, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    cli_result_free(&r);
    free(eq);
    free(path);
    free(toml);
    cli_env_free(env);
}

static void test_keys_problems_are_reported(void)
{
    cli_env *env = cli_env_new();
    char *src = sources(env);
    char *toml = bs_xasprintf("%s[keys]\nsearch = [\"F3\"]\nhome = [\"F3\"]\nselect = []\nmenu = [\"NoSuchKeyName\", \"F4\"]\n", src);
    free(src);
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ [keys] binds \"F3\" to both search and home.");
    CHECK_CONTAINS(r.out, "✗ [keys] leaves select with no key");
    CHECK_CONTAINS(r.out, "! [keys] menu: \"NoSuchKeyName\" isn't an SDL key name, so it is skipped.");
    free(toml);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_bad_usage_exits_2(void)
{
    cli_env *env = cli_env_new();
    cli_result b = cli_run(env, "--bench", "--check", NULL);
    CHECK_INT(b.exit_code, 2);
    CHECK_CONTAINS(b.err, "--bench takes only --config");
    cli_result_free(&b);
    b = cli_run(env, "--help", NULL);
    CHECK_CONTAINS(b.out, "--bench");
    cli_result_free(&b);
    cli_result r = cli_run(env, "--frobnicate", NULL);
    CHECK_INT(r.exit_code, 2);
    CHECK_CONTAINS(r.err, "unknown option \"--frobnicate\"");
    CHECK_CONTAINS(r.err, "Usage: bigscreen");
    cli_result_free(&r);
    r = cli_run(env, "--config", NULL);
    CHECK_INT(r.exit_code, 2);
    CHECK_CONTAINS(r.err, "--config needs a path");
    cli_result_free(&r);
    r = cli_run(env, "--help", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "--check");
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_good_config_passes);
    RUN(test_missing_to_fails);
    RUN(test_to_that_is_a_file_fails);
    RUN(test_warnings_alone_pass);
    RUN(test_every_config_problem_is_listed);
    RUN(test_toml_syntax_error_fails);
    RUN(test_unwritable_cache_dir_fails);
    RUN(test_config_flag_is_honoured);
    RUN(test_keys_problems_are_reported);
    RUN(test_bad_usage_exits_2);
    return test_report();
}
