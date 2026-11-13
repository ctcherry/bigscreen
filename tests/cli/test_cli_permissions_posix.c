/* POSIX file permissions in --check, --check --files and first launch:
 * chmod'd files and dirs, the config's mode, and the template's. Root
 * reads and writes anything, so the whole file is skipped as root. */
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../test.h"
#include "sources_fixture.h"

static unsigned file_mode(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (unsigned)(st.st_mode & 0777) : 0;
}

/* The fixture's sources with a [[path_map]] rule for each, at `mode`. */
static void write_config(sources_fixture *f, unsigned mode)
{
    char *sections = sources_fixture_sections(f, "a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    char *toml = bs_xasprintf("%s"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\nsource = \"sonarr\"\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\nsource = \"radarr\"\n",
                              sections, f->tv, f->movies);
    cli_env_write_config(f->env, toml, mode);
    free(toml);
    free(sections);
}

static void test_first_launch_template_is_private(void)
{
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_INT(file_mode(env->config_path), 0600);
    cli_result_free(&r);
    cli_env_free(env);
}

/* XC-13: the log is created 0600 (it names the Household's titles and the
 * Media Share's paths), private on its own, not only by its 0700 folder;
 * the Supervisor's own lines create it so too. Run with a umask that
 * would leave it world-readable. */
static void test_the_log_is_created_private(void)
{
    mode_t old = umask(022);
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, NULL);
    cli_result_free(&r);
    CHECK_INT(file_mode(env->log_path), 0600);
    cli_env_free(env);
    umask(old);
}

static void test_a_config_others_can_read_is_a_warning(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f, 0644);
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "! The config file ");
    CHECK_CONTAINS(r.out, "is readable by other users, who can see your API keys. Run chmod 600 ");
    CHECK_CONTAINS(r.out, "Startup checks passed with 1 warning.");
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_unwritable_cache_dir_fails(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f, 0600);
    char *cache = cli_env_mkdir(f.env, "home/.cache/bigscreen");
    chmod(cache, 0500);
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ bigscreen can't write to its cache folder ~/.cache/bigscreen (Permission denied). Check that folder's permissions.");
    free(cache);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_unreadable_sample(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    char *ep = bs_path_join(BS_PATH_POSIX, f.tv, "Bluey/Season 1/Bluey - S01E01.mkv");
    chmod(ep, 0000);
    write_config(&f, 0600);
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    char *line = bs_xasprintf("✗ bigscreen isn't allowed to read Sonarr's sample file %s. Check its permissions on the NAS.", ep);
    CHECK_CONTAINS(r.out, line);
    free(line);
    free(ep);
    cli_result_free(&r);
    sources_fixture_free(&f);
}

static void test_unreadable_files_are_grouped(void)
{
    sources_fixture f;
    sources_fixture_init(&f);
    write_config(&f, 0600);
    cli_source_route(f.radarr, "/api/v3/movie", 200,
                     "[{\"id\":1,\"tmdbId\":1,\"title\":\"Good\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Good/good.mkv\"}},"
                     "{\"id\":2,\"tmdbId\":2,\"title\":\"Locked\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Locked/locked.mkv\"}}]");
    cli_source_route(f.sonarr, "/api/v3/series", 200,
                     "[{\"id\":9,\"tvdbId\":99,\"title\":\"Bluey\",\"path\":\"/tv/Bluey\",\"monitored\":true,"
                     "\"statistics\":{\"episodeFileCount\":1}}]");
    cli_source_route(f.sonarr, "/api/v3/episode?seriesId=9&includeEpisodeFile=true", 200,
                     "[{\"id\":92,\"seriesId\":9,\"tvdbId\":992,\"episodeFileId\":2,\"seasonNumber\":1,\"episodeNumber\":2,"
                     "\"hasFile\":true,\"monitored\":true,\"episodeFile\":{\"id\":2,\"seriesId\":9,\"path\":\"/tv/Bluey/S01E02.mkv\"}}]");
    free(cli_env_write(f.env, "share/nas/Public/Movies/Good/good.mkv", "video", 0644));
    char *locked = cli_env_write(f.env, "share/nas/Public/Movies/Locked/locked.mkv", "video", 0000);
    char *locked_ep = cli_env_write(f.env, "share/nas/Public/TV/Bluey/S01E02.mkv", "video", 0000);

    cli_result r = cli_run(f.env, "--check", "--files", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "Checked 3 files (2 Movie, 1 Episode).");
    CHECK_CONTAINS(r.out, "✗ Permission denied: 2 files. bigscreen isn't allowed to read these. "
                          "Check their permissions on the NAS.");
    char *line = bs_xasprintf("\n  %s\n  %s\n", locked, locked_ep); /* sorted: Movies before TV */
    CHECK_CONTAINS(r.out, line);
    free(line);
    CHECK_NOT_CONTAINS(r.out, "Read error");
    CHECK_NOT_CONTAINS(r.out, "good.mkv");
    CHECK_CONTAINS(r.out, "2 of 3 files can't be played.");
    cli_result_free(&r);

    chmod(locked, 0644);
    chmod(locked_ep, 0644);
    free(locked);
    free(locked_ep);
    sources_fixture_free(&f);
}

int main(void)
{
    if (geteuid() == 0) {
        printf("skipped: root reads and writes anything\n");
        return 77;
    }
    RUN(test_first_launch_template_is_private);
    RUN(test_the_log_is_created_private);
    RUN(test_a_config_others_can_read_is_a_warning);
    RUN(test_unwritable_cache_dir_fails);
    RUN(test_unreadable_sample);
    RUN(test_unreadable_files_are_grouped);
    return test_report();
}
