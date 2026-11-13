/* `bigscreen --check`, non-blocking tier: against a fake Sonarr and Radarr
 * over real HTTP, and a temp Media Share. An unreadable sample file is in
 * test_cli_permissions_posix.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "sources_fixture.h"

static void write_config(sources_fixture *f, const char *sonarr_key, const char *radarr_key, const char *extra)
{
    char *sections = sources_fixture_sections(f, sonarr_key, radarr_key);
    char *toml = bs_xasprintf("%s"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\nsource = \"sonarr\"\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\nsource = \"radarr\"\n%s",
                              sections, f->tv, f->movies, extra);
    cli_env_write_config(f->env, toml, 0600);
    free(toml);
    free(sections);
}

static void check_requests_are_safe(const cli_source *source, const char *key)
{
    char *log = cli_source_requests(source);
    CHECK(log && *log);
    char *expected_key = bs_xasprintf(" key=%s\n", key);
    for (char *line = log; line && *line;) {
        char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line + 1) : strlen(line);
        char *one = bs_xstrndup(line, n);
        CHECK_AT(strncmp(one, "GET /api/v3/", 12) == 0, __FILE__, __LINE__, "not a GET under /api/v3: %s", one);
        CHECK_NOT_CONTAINS(one, "apikey");
        CHECK_NOT_CONTAINS(one, "?" "api_key");
        CHECK_CONTAINS(one, expected_key);
        free(one);
        line += n;
    }
    free(expected_key);
    free(log);
}

static void test_healthy_sources_pass(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0", "");
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    char *line = bs_xasprintf("✓ Sonarr 4.0.20.1 at %s answered.", cli_source_url(f.sonarr));
    CHECK_CONTAINS(r.out, line);
    free(line);
    char *tv = cli_display_path(f.tv), *movies = cli_display_path(f.movies);
    line = bs_xasprintf("✓ Sonarr root folder /tv/ maps to %s, and a sample file there is readable.", tv);
    CHECK_CONTAINS(r.out, line);
    free(line);
    line = bs_xasprintf("✓ Radarr root folder /movies/ maps to %s, and a sample file there is readable.", movies);
    CHECK_CONTAINS(r.out, line);
    free(line);
    free(tv);
    free(movies);
    CHECK_CONTAINS(r.out, "Startup checks passed.");
    check_requests_are_safe(f.sonarr, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
    check_requests_are_safe(f.radarr, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

/* CF-7: a URL with a password in it is shown without it in every source
 * sentence (the wrong-key line here), through one helper. */
static void test_url_credentials_are_not_shown(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    const char *url = cli_source_url(f.sonarr); /* http://127.0.0.1:port */
    char *with_pw = bs_xasprintf("http://admin:hunter2pw@%s", url + strlen("http://"));
    char *toml = bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"ffffffffffffffffffffffffffffffff\"\n"
                              "[radarr]\nurl = \"%s\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n",
                              with_pw, cli_source_url(f.radarr));
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--check", NULL);
    char *line = bs_xasprintf("Sonarr at %s rejected the API key.", url);
    CHECK_CONTAINS(r.out, line);
    CHECK_NOT_CONTAINS(r.out, "hunter2pw");
    CHECK_NOT_CONTAINS(r.err, "hunter2pw");
    free(line);
    free(toml);
    free(with_pw);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_wrong_key(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f, "ffffffffffffffffffffffffffffffff", "0f9e8d7c6b5a49382716f5e4d3c2b1a0", "");
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    char *line = bs_xasprintf("✗ Sonarr at %s rejected the API key. Copy the key from Sonarr's Settings > General into sonarr.api_key.",
                              cli_source_url(f.sonarr));
    CHECK_CONTAINS(r.out, line);
    CHECK_CONTAINS(r.out, "✓ Radarr root folder /movies/");
    CHECK_NOT_CONTAINS(r.out, "Sonarr root folder");
    CHECK_CONTAINS(r.out, "Startup checks failed: 1 problem.");
    free(line);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_wrong_key_from_key_file(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *key_file = cli_env_write(f.env, "home/.config/bigscreen/radarr.key", "ffffffffffffffffffffffffffffffff\n", 0600);
    char *sonarr = bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n", cli_source_url(f.sonarr));
    char *toml = bs_xasprintf("%s[radarr]\nurl = \"%s\"\napi_key_file = \"%s\"\n"
                              "[[path_map]]\nfrom = \"/\"\nto = \"%s\"\n",
                              sonarr, cli_source_url(f.radarr), key_file, f.share);
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "rejected the API key. Copy the key from Radarr's Settings > General into radarr.api_key_file.");
    free(toml);
    free(sonarr);
    free(key_file);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_unreachable_source(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *nowhere = cli_unreachable_url();
    char *toml = bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"
                              "[radarr]\nurl = \"%s\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n",
                              cli_source_url(f.sonarr), nowhere, f.tv);
    cli_env_write_config(f.env, toml, 0600);
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    char *line = bs_xasprintf("✗ Can't reach Radarr at %s (connection refused). Check radarr.url and that Radarr is running.",
                              nowhere);
    CHECK_CONTAINS(r.out, line);
    CHECK_CONTAINS(r.out, "✓ Sonarr root folder /tv/");
    free(line);
    free(toml);
    free(nowhere);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_unmapped_root_folder_and_missing_sample(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    cli_source_route(f.sonarr, "/api/v3/rootfolder", 200, "[{\"path\":\"/tv/\"},{\"path\":\"/anime/\"}]");
    char *dune = bs_path_join(cli_path_style(), f.movies, "Dune (2021)/Dune (2021).mkv");
    remove(dune);
    write_config(&f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0", "");
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ Sonarr root folder /anime/ has no path mapping. Run bigscreen paths on this machine.");
    char *movies = cli_display_path(f.movies), *shown = cli_display_path(dune);
    char *line = bs_xasprintf("✗ Radarr root folder /movies/ maps to %s, but its sample file isn't there: %s. Check the [[path_map]] rule for /movies/, or run bigscreen paths.",
                              movies, shown);
    CHECK_CONTAINS(r.out, line);
    CHECK_CONTAINS(r.out, "Startup checks failed: 2 problems.");
    free(line);
    free(movies);
    free(shown);
    free(dune);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

int main(void)
{
    RUN(test_healthy_sources_pass);
    RUN(test_wrong_key);
    RUN(test_url_credentials_are_not_shown);
    RUN(test_wrong_key_from_key_file);
    RUN(test_unreachable_source);
    RUN(test_unmapped_root_folder_and_missing_sample);
    return test_report();
}
