/* `bigscreen paths [--share-root <dir>]`: suggested [[path_map]] blocks
 * with a ✓/✗ per root folder, against fake sources and a temp share tree.
 * The share discovery itself (mapped drives, host shares) is PC-only; the
 * core tests cover its policy with a fake list (test_path_suggest.c). */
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

/* A path as `paths` prints it in TOML: a literal string ('...') when it
 * holds backslashes (Windows), else a basic one. Free it. */
static char *toml_path(const char *shown)
{
    return strchr(shown, '\\') ? bs_xasprintf("'%s'", shown) : bs_xasprintf("\"%s\"", shown);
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
    /* It leads with the roots searched. */
    char *shown_share = cli_display_path(f.share);
    char *line = bs_xasprintf("Searched: %s\n", shown_share);
    CHECK(strncmp(r.out, line, strlen(line)) == 0);
    free(line);
    free(shown_share);
    line = bs_xasprintf("✓ Sonarr root folder /tv/ is %s on this machine.", tv);
    CHECK_CONTAINS(r.out, line);
    free(line);
    line = bs_xasprintf("✓ Radarr root folder /movies/ is %s on this machine.", movies);
    CHECK_CONTAINS(r.out, line);
    free(line);
    line = bs_xasprintf("Paste these rules into %s,", f.env->shown_config);
    CHECK_CONTAINS(r.out, line);
    free(line);
    char *to = toml_path(tv);
    char *block = bs_xasprintf("[[path_map]]\nfrom = \"/tv\"\nto = %s\nsource = \"sonarr\"\n", to);
    CHECK_CONTAINS(r.out, block);
    free(block);
    free(to);
    to = toml_path(movies);
    block = bs_xasprintf("[[path_map]]\nfrom = \"/movies\"\nto = %s\nsource = \"radarr\"\n", to);
    CHECK_CONTAINS(r.out, block);
    free(block);
    free(to);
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
    char *to = toml_path(movies);
    char *block = bs_xasprintf("[[path_map]]\nfrom = 'D:\\Media\\Movies'\nto = %s\nsource = \"radarr\"\n", to);
    CHECK_CONTAINS(r.out, block);
    free(block);
    free(to);
    free(movies);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_same_path_needs_no_rule(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_sources_config(&f);
    /* Radarr's root folder is already this machine's path. */
    char *body = bs_xasprintf("[{\"id\":1,\"path\":\"%s\"}]", f.movies);
    cli_source_route(f.radarr, "/api/v3/rootfolder", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":2,\"tmdbId\":438631,\"title\":\"Dune\",\"hasFile\":true,"
                        "\"movieFile\":{\"path\":\"%s/Dune (2021)/Dune (2021).mkv\"}}]",
                        f.movies);
    cli_source_route(f.radarr, "/api/v3/movie", 200, body);
    free(body);
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 0);
    char *line = bs_xasprintf("✓ Radarr root folder %s is the same path on this machine; no rule needed.", f.movies);
    CHECK_CONTAINS(r.out, line);
    free(line);
    CHECK_CONTAINS(r.out, "✓ Sonarr root folder /tv/ is ");
    CHECK_CONTAINS(r.out, "source = \"sonarr\"");
    CHECK_NOT_CONTAINS(r.out, "source = \"radarr\"");
    cli_result_free(&r);

    /* Every root folder as-is: nothing to paste. */
    body = bs_xasprintf("[{\"id\":1,\"path\":\"%s\"}]", f.tv);
    cli_source_route(f.sonarr, "/api/v3/rootfolder", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":1,\"seriesId\":9,\"path\":\"%s/Bluey/Season 1/Bluey - S01E01.mkv\"}]", f.tv);
    cli_source_route(f.sonarr, "/api/v3/episodefile?seriesId=9", 200, body);
    free(body);
    r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_NOT_CONTAINS(r.out, "[[path_map]]");
    CHECK_NOT_CONTAINS(r.out, "Paste these rules");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

/* Without --share-root, Windows looks at the network drives and the
 * sources' hosts' shares, a host given as an IP by its name first. Wine has
 * none to find, so this only proves the discovery runs and reports
 * cleanly; the PC run (skip notes for shares it can't open) is in the
 * hardware checklist. On Linux it would search the real /var/mnt, so it is skipped. */
static void test_without_share_root_on_windows(void)
{
    if (cli_path_style() != BS_PATH_WINDOWS)
        return;
    sources_fixture f;
    sources_fixture_init(&f);
    write_sources_config(&f);
    cli_result r = cli_run(f.env, "paths", NULL);
    CHECK(r.exit_code == 0 || r.exit_code == 1);
    CHECK(strncmp(r.out, "Searched: ", 10) == 0);
    CHECK_CONTAINS(r.out, "Sonarr root folder /tv/");
    /* The fake sources are at 127.0.0.1: an IP, so its shares are asked
     * for by its name from a reverse lookup first. */
    CHECK(strstr(r.err, "paths: 127.0.0.1 is ") || strstr(r.err, "paths: 127.0.0.1 has no name in DNS"));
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
    char *setup = bs_xasprintf("✗ bigscreen needs setting up: edit %s, then run bigscreen paths.", f.env->shown_config);
    CHECK_CONTAINS(r.out, setup);
    free(setup);
    cli_result_free(&r);

    write_sources_config(&f);
    char *nope = bs_path_join(cli_path_style(), f.share, "nope");
    r = cli_run(f.env, "paths", "--share-root", nope, NULL);
    CHECK_INT(r.exit_code, 1);
    char *shown = cli_display_path(nope);
    char *line = bs_xasprintf(cli_path_style() == BS_PATH_WINDOWS
                                  ? "✗ The share root %s doesn't exist. Pass the drive or share the Media Share is on, such as Z: or \\\\nas\\media."
                                  : "✗ The share root %s doesn't exist. Pass the folder the Media Share is mounted under, such as /var/mnt.",
                              shown);
    CHECK_CONTAINS(r.out, line);
    CHECK_NOT_CONTAINS(r.out, "skipped"); /* named by the admin: a problem, not a skip */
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

int main(void)
{
    RUN(test_finds_both_root_folders);
    RUN(test_missing_root_folder_is_marked);
    RUN(test_empty_root_folder_matches_by_name);
    RUN(test_windows_root_folder);
    RUN(test_same_path_needs_no_rule);
    RUN(test_without_share_root_on_windows);
    RUN(test_source_problems_are_reported);
    RUN(test_bad_share_root_and_no_config);
    return test_report();
}
