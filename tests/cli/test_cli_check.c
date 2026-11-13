/* `bigscreen --check`: the blocking tier, printed, with the exit code.
 * The permission cases are in test_cli_permissions_posix.c. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "cli_harness.h"

/* A fake Sonarr and Radarr that answer with one root folder each and no
 * files yet, so the non-blocking tier passes; returns their config. */
static char *sources(cli_env *env)
{
    cli_source *sonarr = cli_source_start(env, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
    cli_source *radarr = cli_source_start(env, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_source_route(sonarr, "/api/v3/system/status", 200, "{\"appName\":\"Sonarr\",\"version\":\"4.0.20\"}");
    cli_source_route(radarr, "/api/v3/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6.4.4\"}");
    cli_source_route(sonarr, "/api/v3/rootfolder", 200, "[{\"path\":\"/data/tv\"}]");
    cli_source_route(radarr, "/api/v3/rootfolder", 200, "[{\"path\":\"/data/movies\"}]");
    cli_source_route(sonarr, "/api/v3/series", 200, "[]");
    cli_source_route(radarr, "/api/v3/movie", 200, "[]");
    return bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n[radarr]\nurl = \"%s\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n",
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
    char *lines[] = {
        bs_xasprintf("✓ The config file %s is valid.", env->shown_config),
        bs_xstrdup("✓ [[path_map]] rule 1 to \""),
        cli_display_path("share/tv\" exists."),
        bs_xstrdup("✓ [[path_map]] rule 2 to \""),
        bs_xasprintf("✓ The cache folder %s is writable.", env->shown_cache),
        bs_xasprintf("✓ The data folder %s is writable.", env->shown_data),
        bs_xasprintf("✓ The state and log folder %s is writable.", env->shown_state),
    };
    for (size_t i = 0; i < sizeof lines / sizeof lines[0]; i++) {
        CHECK_CONTAINS(r.out, lines[i]);
        free(lines[i]);
    }
    CHECK_CONTAINS(r.out, "Startup checks passed.");
    CHECK_NOT_CONTAINS(r.out, "✗");
    free(toml);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_missing_to_fails(void)
{
    cli_env *env = cli_env_new();
    char *missing = bs_path_join(cli_path_style(), env->root, "share/nope");
    char *src = sources(env);
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/data\"\nto = \"%s\"\n", src, missing);
    free(src);
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    char *shown = cli_display_path(missing);
    char *expected = bs_xasprintf("✗ [[path_map]] rule 1 to \"%s\" doesn't exist. Check that the Media Share is mounted, or fix the path.", shown);
    free(shown);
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
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "! Unknown key colour is ignored. Check its spelling against the template. (line 1)");
    CHECK_CONTAINS(r.out, "Startup checks passed with 1 warning.");
    free(toml);
    cli_result_free(&r);
    cli_env_free(env);
}

/* Ticket 30: the read-ahead cache's size; a bad value names the key. */
static void test_cache_mb_is_checked(void)
{
    cli_env *env = cli_env_new();
    char *toml = config_with_share(env, "[playback]\ncache_mb = 1024\n");
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "Startup checks passed.");
    cli_result_free(&r);
    free(toml);

    toml = config_with_share(env, "[playback]\ncache_mb = 8192\n");
    cli_env_write_config(env, toml, 0600);
    r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ playback.cache_mb is 8192 but must be between 0 and 4096. Set it to 500, or 0 to "
                          "leave the cache to mpv (cache=auto). (line 2)");
    cli_result_free(&r);
    free(toml);
    cli_env_free(env);
}

/* Windows ticket 33: the accent colour. A bad one only warns, naming the
 * key, and the checks pass (the amber is used). */
static void test_accent_is_checked(void)
{
    cli_env *env = cli_env_new();
    char *toml = config_with_share(env, "[ui]\naccent = \"#3CC8C8\"\n");
    cli_env_write_config(env, toml, 0600);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "Startup checks passed.");
    cli_result_free(&r);
    free(toml);

    toml = config_with_share(env, "[ui]\naccent = [300, 0, 0]\n");
    cli_env_write_config(env, toml, 0600);
    r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "! ui.accent [300, 0, 0] has a value outside 0-255. Each of red, green and blue is 0 to "
                          "255, such as [255, 189, 92]. Using the default amber. (line 2)");
    CHECK_CONTAINS(r.out, "Startup checks passed with 1 warning.");
    cli_result_free(&r);
    free(toml);
    cli_env_free(env);
}

static void test_every_config_problem_is_listed(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env,
                         "watched_threshold = 120\nquick_check_interval = \"30s\"\nlog_level = \"loud\"\n"
                         "[sonarr]\nurl = \"nas:8989\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"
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

static void test_config_flag_is_honoured(void)
{
    cli_env *env = cli_env_new();
    char *toml = config_with_share(env, "");
    char *path = cli_env_write(env, "elsewhere/bigscreen.toml", toml, 0600);
    cli_env_write_config(env, "this is not toml", 0600);
    cli_result r = cli_run(env, "--check", "--config", path, NULL);
    CHECK_INT(r.exit_code, 0);
    char *valid = cli_display_path("elsewhere/bigscreen.toml is valid.");
    CHECK_CONTAINS(r.out, valid);
    free(valid);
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

/* --help names this OS's default config file, in its own spelling. */
static void test_help_names_the_default_config_for_this_os(void)
{
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, "--help", NULL);
    CHECK_INT(r.exit_code, 0);
    if (cli_path_style() == BS_PATH_WINDOWS) {
        CHECK_CONTAINS(r.out, "%APPDATA%\\bigscreen\\config.toml");
        CHECK(strstr(r.out, "XDG") == NULL);
    } else {
        CHECK_CONTAINS(r.out, "$XDG_CONFIG_HOME/bigscreen/config.toml");
        CHECK(strstr(r.out, "APPDATA") == NULL);
    }
    cli_result_free(&r);
    /* The usage on a bad option says the same. */
    r = cli_run(env, "--frobnicate", NULL);
    CHECK_CONTAINS(r.err, cli_path_style() == BS_PATH_WINDOWS ? "%APPDATA%" : "$XDG_CONFIG_HOME");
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
    RUN(test_cache_mb_is_checked);
    RUN(test_accent_is_checked);
    RUN(test_every_config_problem_is_listed);
    RUN(test_toml_syntax_error_fails);
    RUN(test_config_flag_is_honoured);
    RUN(test_keys_problems_are_reported);
    RUN(test_bad_usage_exits_2);
    RUN(test_help_names_the_default_config_for_this_os);
    return test_report();
}
