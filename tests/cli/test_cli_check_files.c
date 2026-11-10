/* `bigscreen --check --files` (ticket 21): against a fake Sonarr and Radarr
 * over real HTTP and a temp Media Share with chmod'd and missing files.
 * Every file is opened through Path Mapping; failures are grouped by
 * reason with their paths; nothing is written. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../test.h"
#include "sources_fixture.h"

static void write_config(sources_fixture *f)
{
    char *sections = sources_fixture_sections(f, "sonarr-key", "radarr-key");
    char *toml = bs_xasprintf("%s"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\nsource = \"sonarr\"\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\nsource = \"radarr\"\n",
                              sections, f->tv, f->movies);
    cli_env_write_config(f->env, toml, 0600);
    free(toml);
    free(sections);
}

static const char movies_json[] =
    "[{\"id\":1,\"tmdbId\":1,\"title\":\"Good\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Good/good.mkv\"}},"
    "{\"id\":2,\"tmdbId\":2,\"title\":\"Locked\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Locked/locked.mkv\"}},"
    "{\"id\":3,\"tmdbId\":3,\"title\":\"Gone\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Gone/gone.mkv\"}},"
    "{\"id\":4,\"tmdbId\":4,\"title\":\"Elsewhere\",\"hasFile\":true,\"movieFile\":{\"path\":\"/films/e.mkv\"}},"
    "{\"id\":5,\"tmdbId\":5,\"title\":\"Wanted\",\"hasFile\":false}]";

static const char series_json[] =
    "[{\"id\":9,\"tvdbId\":99,\"title\":\"Bluey\",\"path\":\"/tv/Bluey\",\"monitored\":true,"
    "\"statistics\":{\"episodeFileCount\":2}}]";

static const char episodes_json[] =
    "[{\"id\":91,\"seriesId\":9,\"tvdbId\":991,\"episodeFileId\":1,\"seasonNumber\":1,\"episodeNumber\":1,"
    "\"hasFile\":true,\"monitored\":true,\"episodeFile\":{\"id\":1,\"seriesId\":9,\"path\":\"/tv/Bluey/S01E01.mkv\"}},"
    "{\"id\":92,\"seriesId\":9,\"tvdbId\":992,\"episodeFileId\":2,\"seasonNumber\":1,\"episodeNumber\":2,"
    "\"hasFile\":true,\"monitored\":true,\"episodeFile\":{\"id\":2,\"seriesId\":9,\"path\":\"/tv/Bluey/S01E02.mkv\"}},"
    "{\"id\":93,\"seriesId\":9,\"tvdbId\":993,\"episodeFileId\":2,\"seasonNumber\":1,\"episodeNumber\":3,"
    "\"hasFile\":true,\"monitored\":true,\"episodeFile\":{\"id\":2,\"seriesId\":9,\"path\":\"/tv/Bluey/S01E02.mkv\"}}]";

static void test_unreadable_files_are_grouped_by_reason(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f);
    cli_source_route(f.radarr, "/api/v3/movie", 200, movies_json);
    cli_source_route(f.sonarr, "/api/v3/series", 200, series_json);
    cli_source_route(f.sonarr, "/api/v3/episode?seriesId=9&includeEpisodeFile=true", 200, episodes_json);
    free(cli_env_write(f.env, "share/nas/Public/Movies/Good/good.mkv", "video", 0644));
    char *locked = cli_env_write(f.env, "share/nas/Public/Movies/Locked/locked.mkv", "video", 0000);
    free(cli_env_write(f.env, "share/nas/Public/TV/Bluey/S01E01.mkv", "video", 0644));
    char *locked_ep = cli_env_write(f.env, "share/nas/Public/TV/Bluey/S01E02.mkv", "video", 0000);
    chmod(locked, 0000);
    chmod(locked_ep, 0000);
    char *gone = bs_path_join(BS_PATH_POSIX, f.movies, "Gone/gone.mkv");

    cli_result r = cli_run(f.env, "--check", "--files", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "Checked 6 files (4 Movie, 2 Episode).");
    CHECK_CONTAINS(r.out, "✗ Not found: 1 file.");
    char *line = bs_xasprintf("\n  %s\n", gone);
    CHECK_CONTAINS(r.out, line);
    free(line);
    CHECK_CONTAINS(r.out, "✗ Permission denied: 2 files. bigscreen isn't allowed to read these. "
                          "Check their permissions on the NAS.");
    line = bs_xasprintf("\n  %s\n  %s\n", locked, locked_ep); /* sorted: Movies before TV */
    CHECK_CONTAINS(r.out, line);
    free(line);
    CHECK_NOT_CONTAINS(r.out, "Read error");
    CHECK_CONTAINS(r.out, "✗ No path mapping: 1 file.");
    CHECK_CONTAINS(r.out, "\n  /films/e.mkv\n");
    CHECK_NOT_CONTAINS(r.out, "good.mkv");
    CHECK_NOT_CONTAINS(r.out, "S01E01.mkv");
    CHECK_CONTAINS(r.out, "4 of 6 files can't be played.");
    /* It never writes marks: not even a catalog.db. */
    char *catalog = bs_path_join(BS_PATH_POSIX, f.env->cache_home, "bigscreen/catalog.db");
    CHECK(access(catalog, F_OK) != 0);
    free(catalog);
    cli_result_free(&r);

    chmod(locked, 0644);
    chmod(locked_ep, 0644);
    free(locked);
    free(locked_ep);
    free(gone);
    sources_fixture_free(&f);
}

static void test_every_file_readable_passes(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f);
    cli_source_route(f.sonarr, "/api/v3/series", 200, series_json);
    cli_source_route(f.sonarr, "/api/v3/episode?seriesId=9&includeEpisodeFile=true", 200,
                     "[{\"id\":91,\"seriesId\":9,\"tvdbId\":991,\"episodeFileId\":1,\"seasonNumber\":1,"
                     "\"episodeNumber\":1,\"hasFile\":true,\"monitored\":true,\"episodeFile\":{\"id\":1,"
                     "\"seriesId\":9,\"path\":\"/tv/Bluey/Season 1/Bluey - S01E01.mkv\"}}]");
    cli_result r = cli_run(f.env, "--check", "--files", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "Checked 2 files (1 Movie, 1 Episode).");
    CHECK_CONTAINS(r.out, "Every file is readable.");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_a_source_that_cant_be_reached_fails(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f);
    cli_source_route(f.radarr, "/api/v3/movie", 500, "oops");
    cli_result r = cli_run(f.env, "--check", "--files", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ Radarr");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

/* A real library takes a while (70 s on linuxbox): a progress line goes to
 * stderr every BS_FILE_CHECK_PROGRESS_EVERY files, stdout stays the report. */
static void test_a_long_run_prints_progress_on_stderr(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f);
    char *json = bs_xstrdup("[");
    for (int i = 1; i <= 260; i++) {
        char *item = bs_xasprintf("%s{\"id\":%d,\"tmdbId\":%d,\"title\":\"M%d\",\"hasFile\":true,"
                                  "\"movieFile\":{\"path\":\"/movies/m%d.mkv\"}}",
                                  i > 1 ? "," : "", i, i, i, i);
        char *joined = bs_xasprintf("%s%s", json, item);
        free(json);
        free(item);
        json = joined;
    }
    char *done = bs_xasprintf("%s]", json);
    free(json);
    cli_source_route(f.radarr, "/api/v3/movie", 200, done);
    cli_source_route(f.sonarr, "/api/v3/series", 200, "[]");
    cli_result r = cli_run(f.env, "--check", "--files", NULL);
    CHECK_CONTAINS(r.out, "Checked 260 files (260 Movie, 0 Episode).");
    CHECK_CONTAINS(r.err, "… 250 files checked");
    CHECK_NOT_CONTAINS(r.out, "files checked");
    cli_result_free(&r);
    free(done);
    sources_fixture_free(&f);
}

static void test_files_needs_check(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    cli_result r = cli_run(f.env, "--files", NULL);
    CHECK_INT(r.exit_code, 2);
    CHECK_CONTAINS(r.err, "--files goes with --check");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

int main(void)
{
    if (geteuid() == 0) {
        printf("skipped: root reads chmod 000 files\n");
        return 77;
    }
    RUN(test_unreadable_files_are_grouped_by_reason);
    RUN(test_every_file_readable_passes);
    RUN(test_a_source_that_cant_be_reached_fails);
    RUN(test_a_long_run_prints_progress_on_stderr);
    RUN(test_files_needs_check);
    return test_report();
}
