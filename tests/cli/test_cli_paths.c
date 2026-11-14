/* `bigscreen paths [--share-root <dir>]`: suggested [[path_map]] blocks
 * with a ✓/✗ per root folder, against fake sources and a temp share tree.
 * The share discovery itself (mapped drives, host shares) is PC-only; the
 * core tests cover its policy with a fake list (test_path_suggest.c). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "sources_fixture.h"

static void write_sources_config(sources_fixture *f)
{
    char *sections = sources_fixture_sections(f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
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
    char *sections = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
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

static void test_same_path_gets_an_identity_rule(void)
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
    char *line = bs_xasprintf("✓ Radarr root folder %s is the same path on this machine.\n", f.movies);
    CHECK_CONTAINS(r.out, line);
    free(line);
    CHECK_NOT_CONTAINS(r.out, "no rule needed");
    CHECK_CONTAINS(r.out, "✓ Sonarr root folder /tv/ is ");
    CHECK_CONTAINS(r.out, "source = \"sonarr\"");
    /* CF-1: Path Mapping never passes a path through, so the as-is folder
     * gets an identity rule. */
    char *movies = cli_display_path(f.movies);
    char *to = toml_path(movies);
    char *from = toml_path(f.movies); /* as the source reported it; `to` as this machine spells it */
    char *block = bs_xasprintf("[[path_map]]\nfrom = %s\nto = %s\nsource = \"radarr\"\n", from, to);
    CHECK_CONTAINS(r.out, block);
    free(block);
    free(from);
    free(to);
    free(movies);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

/* CF-1, the seam: `paths` on a machine where every root folder is already
 * the same path, then `--check --files` with the rules it printed. Before
 * the fix `paths` printed no rule and the check said "No path mapping". */
static void test_as_is_rules_pass_the_check(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *body = bs_xasprintf("[{\"id\":1,\"path\":\"%s\"}]", f.tv);
    cli_source_route(f.sonarr, "/api/v3/rootfolder", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":9,\"title\":\"Bluey\",\"path\":\"%s/Bluey\",\"monitored\":true,"
                        "\"statistics\":{\"episodeFileCount\":1}}]",
                        f.tv);
    cli_source_route(f.sonarr, "/api/v3/series", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":1,\"seriesId\":9,\"path\":\"%s/Bluey/Season 1/Bluey - S01E01.mkv\"}]", f.tv);
    cli_source_route(f.sonarr, "/api/v3/episodefile?seriesId=9", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":1,\"seriesId\":9,\"episodeFileId\":1,\"seasonNumber\":1,\"episodeNumber\":1,"
                        "\"hasFile\":true,\"monitored\":true,\"episodeFile\":{\"id\":1,\"seriesId\":9,"
                        "\"path\":\"%s/Bluey/Season 1/Bluey - S01E01.mkv\"}}]",
                        f.tv);
    cli_source_route(f.sonarr, "/api/v3/episode?seriesId=9&includeEpisodeFile=true", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":1,\"path\":\"%s\"}]", f.movies);
    cli_source_route(f.radarr, "/api/v3/rootfolder", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":2,\"tmdbId\":438631,\"title\":\"Dune\",\"hasFile\":true,"
                        "\"movieFile\":{\"path\":\"%s/Dune (2021)/Dune (2021).mkv\"}}]",
                        f.movies);
    cli_source_route(f.radarr, "/api/v3/movie", 200, body);
    free(body);
    write_sources_config(&f);
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK_INT(r.exit_code, 0);
    const char *rules = strstr(r.out, "[[path_map]]\nfrom");
    CHECK(rules != NULL);
    if (rules) {
        char *sections = sources_fixture_sections(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
        char *toml = bs_xasprintf("%s%s", sections, rules);
        cli_env_write_config(f.env, toml, 0600);
        free(toml);
        free(sections);
        cli_result c = cli_run(f.env, "--check", "--files", NULL);
        CHECK_INT(c.exit_code, 0);
        CHECK_NOT_CONTAINS(c.out, "No path mapping");
        CHECK_NOT_CONTAINS(c.out, "has no path mapping");
        CHECK_CONTAINS(c.out, "Every file is readable.");
        cli_result_free(&c);
    }
    cli_result_free(&r);
    sources_fixture_free(&f);
}

/* DC-17: a root folder name with a CR and an ESC sequence (from a Catalog
 * Source) is escaped in the TOML and shown as '?' in prose. */
static void test_control_characters_in_a_root_folder(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_sources_config(&f);
    cli_source_route(f.sonarr, "/api/v3/rootfolder", 200, "[{\"id\":1,\"path\":\"/tv\\r\\u001b[31m/\"}]");
    cli_result r = cli_run(f.env, "paths", "--share-root", f.share, NULL);
    CHECK(strchr(r.out, '\r') == NULL);
    CHECK(strchr(r.out, '\033') == NULL);
    CHECK_CONTAINS(r.out, "✗ Sonarr root folder /tv??[31m/ wasn't found");
    CHECK_CONTAINS(r.out, "#from = \"/tv\\u000D\\u001B[31m\"\n");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

/* Without --share-root, Windows looks at the network drives and the
 * sources' hosts' shares, a host given as an IP by its name first. Wine has
 * none to find, so this only proves the discovery runs and reports
 * cleanly; the PC run (skip notes for shares it can't open) is in the
 * hardware checklist (W6). It looks at the account's real drives (the
 * test's USERPROFILE and APPDATA don't hide them from WNetOpenEnum): on a
 * PC with mapped or remembered shares it would probe and search them, with
 * the OS's timeouts for one that is offline. So it runs only with
 * BIGSCREEN_TEST_REAL_SHARES=1. On Linux it would search the real
 * /var/mnt, so it is skipped there always. */
static void test_without_share_root_on_windows(void)
{
    if (cli_path_style() != BS_PATH_WINDOWS)
        return;
    const char *real = getenv("BIGSCREEN_TEST_REAL_SHARES");
    if (!real || strcmp(real, "1") != 0) {
        fprintf(stderr, "skip test_without_share_root_on_windows: set BIGSCREEN_TEST_REAL_SHARES=1 to search "
                        "this account's real shares\n");
        return;
    }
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
    char *toml = bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"ffffffffffffffffffffffffffffffff\"\n[radarr]\nurl = \"%s\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n",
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
    RUN(test_same_path_gets_an_identity_rule);
    RUN(test_as_is_rules_pass_the_check);
    RUN(test_control_characters_in_a_root_folder);
    RUN(test_without_share_root_on_windows);
    RUN(test_source_problems_are_reported);
    RUN(test_bad_share_root_and_no_config);
    return test_report();
}
