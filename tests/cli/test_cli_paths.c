/* `bigscreen paths --share-root <dir>`: suggested [[path_map]] blocks with
 * a ✓/✗ per root folder, against fake sources and a temp share tree. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "sources_fixture.h"

static void write_sources_config(sources_fixture *f)
{
    char *sections = sources_fixture_sections(f, "sonarr-key", "radarr-key");
    cli_env_write_config(f->env, sections, 0600);
    free(sections);
}

static void test_finds_both_root_folders(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_sources_config(&f);
    char *before = cli_read_file(f.env->config_path);
    char *tv = cli_display_path(f.tv), *movies = cli_display_path(f.movies);
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 0);
    char *line = bs_xasprintf("✓ Sonarr root folder /tv/ is %s on this machine.", tv);
    CHECK_CONTAINS(r.out, line);
    free(line);
    line = bs_xasprintf("✓ Radarr root folder /movies/ is %s on this machine.", movies);
    CHECK_CONTAINS(r.out, line);
    free(line);
    CHECK_CONTAINS(r.out, "Paste these rules into ~/.config/bigscreen/config.toml,");
    char *block = bs_xasprintf("[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\nsource = \"sonarr\"\n", tv);
    CHECK_CONTAINS(r.out, block);
    free(block);
    block = bs_xasprintf("[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\nsource = \"radarr\"\n", movies);
    CHECK_CONTAINS(r.out, block);
    free(block);
    free(tv);
    free(movies);
    CHECK_NOT_CONTAINS(r.out, "✗");
    /* It never writes the config. */
    char *after = cli_read_file(f.env->config_path);
    CHECK_STR(after, before);
    free(before);
    free(after);
    cli_result_free(&r);

    /* The suggested rules, pasted in, pass --check. */
    char *sections = sources_fixture_sections(&f, "sonarr-key", "radarr-key");
    r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    const char *rules = strstr(r.out, "\n[[path_map]]\n");
    char *toml = bs_xasprintf("%s%s", sections, rules ? rules : "");
    cli_env_write_config(f.env, toml, 0600);
    cli_result_free(&r);
    r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "Startup checks passed.");
    free(toml);
    free(sections);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_missing_root_folder_is_marked(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_sources_config(&f);
    cli_source_route(f.radarr, "/api/v3/movie", 200,
                     "[{\"id\":4,\"tmdbId\":329865,\"title\":\"Arrival\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Arrival (2016)/Arrival.mkv\"}}]");
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 1);
    char *share = cli_display_path(f.share);
    char *line = bs_xasprintf("✗ Radarr root folder /movies/ wasn't found under %s (looked for \"Arrival (2016)/Arrival.mkv\").",
                              share);
    CHECK_CONTAINS(r.out, line);
    free(line);
    free(share);
    CHECK_CONTAINS(r.out, "✓ Sonarr root folder /tv/");
    CHECK_CONTAINS(r.out, "#[[path_map]]\n#from = \"/movies\"\n#to = \"\"\n#source = \"radarr\"\n");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_empty_root_folder_matches_by_name(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_sources_config(&f);
    cli_source_route(f.sonarr, "/api/v3/rootfolder", 200, "[{\"path\":\"/tv/\"},{\"path\":\"/data/anime\"}]");
    char *anime = cli_env_mkdir(f.env, "share/nas/Public/Anime");
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 0);
    char *shown = cli_display_path(anime);
    char *line = bs_xasprintf("✓ Sonarr root folder /data/anime looks like %s (matched by folder name; it has no files yet).",
                              shown);
    CHECK_CONTAINS(r.out, line);
    free(line);
    free(shown);
    free(anime);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_windows_root_folder(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_sources_config(&f);
    cli_source_route(f.radarr, "/api/v3/rootfolder", 200, "[{\"path\":\"D:\\\\Media\\\\Movies\\\\\"}]");
    cli_source_route(f.radarr, "/api/v3/movie", 200,
                     "[{\"id\":2,\"tmdbId\":438631,\"title\":\"Dune\",\"hasFile\":true,\"movieFile\":{\"path\":\"D:\\\\Media\\\\Movies\\\\Dune (2021)\\\\Dune (2021).mkv\"}}]");
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 0);
    char *movies = cli_display_path(f.movies);
    char *block = bs_xasprintf("[[path_map]]\nfrom = 'D:\\Media\\Movies'\nto = \"%s\"\nsource = \"radarr\"\n", movies);
    CHECK_CONTAINS(r.out, block);
    free(block);
    free(movies);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_source_problems_are_reported(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *nowhere = cli_unreachable_url();
    char *toml = bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"wrong\"\n[radarr]\nurl = \"%s\"\napi_key = \"r\"\n",
                              cli_source_url(f.sonarr), nowhere);
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ Sonarr at ");
    CHECK_CONTAINS(r.out, "rejected the API key.");
    char *line = bs_xasprintf("✗ Can't reach Radarr at %s (connection refused).", nowhere);
    CHECK_CONTAINS(r.out, line);
    CHECK_NOT_CONTAINS(r.out, "[[path_map]]");
    free(line);
    free(toml);
    free(nowhere);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_bad_share_root_and_no_config(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ bigscreen needs setting up: edit ~/.config/bigscreen/config.toml, then run bigscreen paths.");
    cli_result_free(&r);

    write_sources_config(&f);
    char *nope = bs_path_join(BS_PATH_POSIX, f.share, "nope");
    r = cli_run(f.env, "paths", "--share-root", nope, NULL);
    CHECK_INT(r.exit_code, 1);
    char *shown = cli_display_path(nope);
    char *line = bs_xasprintf("✗ The share root %s doesn't exist. Pass the folder the Media Share is mounted under, such as /var/mnt.", shown);
    CHECK_CONTAINS(r.out, line);
    free(line);
    free(shown);
    free(nope);
    cli_result_free(&r);

    r = cli_run(f.env, "paths", "--share-root", NULL);
    CHECK_INT(r.exit_code, 2);
    CHECK_CONTAINS(r.err, "--share-root needs a folder.");
    cli_result_free(&r);
    r = cli_run(f.env, "--share-root", "/x", NULL);
    CHECK_INT(r.exit_code, 2);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

/* In the Flatpak the XDG dirs are ~/.var/app/<id>/..., with the host's
 * bigscreen dirs bind-mounted inside; paths show as the host names. */
static void test_flatpak_shows_host_names(void)
{
    cli_env *env = cli_env_new();
    char *app = bs_xasprintf("%s/.var/app/io.github.ctcherry.bigscreen", env->home);
    char *e1 = bs_xasprintf("XDG_CONFIG_HOME=%s/config", app);
    char *e2 = bs_xasprintf("XDG_CACHE_HOME=%s/cache", app);
    char *e3 = bs_xasprintf("XDG_DATA_HOME=%s/data", app);
    const char *sandboxed[] = {"FLATPAK_ID=io.github.ctcherry.bigscreen", e1, e2, e3, NULL};
    const char *plain[] = {e1, e2, e3, NULL};
    free(cli_env_write(env, "home/.var/app/io.github.ctcherry.bigscreen/config/bigscreen/config.toml",
                       "[sonarr]\nurl = \"http://127.0.0.1:9\"\napi_key = \"k\"\n"
                       "[radarr]\nurl = \"http://127.0.0.1:9\"\napi_key = \"k\"\n",
                       0600));

    cli_result r = cli_proc_wait(cli_spawn(env, NULL, sandboxed, "--check", NULL));
    CHECK_CONTAINS(r.out, "The config file ~/.config/bigscreen/config.toml is valid.");
    CHECK_CONTAINS(r.out, "The cache folder ~/.cache/bigscreen is writable.");
    CHECK_CONTAINS(r.out, "The data folder ~/.local/share/bigscreen is writable.");
    CHECK_NOT_CONTAINS(r.out, ".var/app");
    /* The startup log line too (stderr), not just the check lines. */
    CHECK_CONTAINS(r.err, "config ~/.config/bigscreen/config.toml");
    CHECK_NOT_CONTAINS(r.err, ".var/app");
    cli_result_free(&r);

    /* Without FLATPAK_ID the same variables show as they are. */
    r = cli_proc_wait(cli_spawn(env, NULL, plain, "--check", NULL));
    CHECK_CONTAINS(r.out, "~/.var/app/io.github.ctcherry.bigscreen/cache/bigscreen");
    cli_result_free(&r);

    free(app);
    free(e1);
    free(e2);
    free(e3);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_flatpak_shows_host_names);
    RUN(test_finds_both_root_folders);
    RUN(test_missing_root_folder_is_marked);
    RUN(test_empty_root_folder_matches_by_name);
    RUN(test_windows_root_folder);
    RUN(test_source_problems_are_reported);
    RUN(test_bad_share_root_and_no_config);
    return test_report();
}
