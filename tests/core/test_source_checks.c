/*
 * The non-blocking startup tier over the fake Catalog Source HTTP port and
 * a temp Media Share: system status sentences, root folder rules, sample
 * files.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/startup.h"
#include "harness.h"

#define SONARR "http://sonarr.test:8989/api/v3"
#define RADARR "http://radarr.test:7878/api/v3"

typedef struct fixture {
    test_env *env;
    bs_paths paths;
    bs_startup *startup;
    char *out; /* the report, one "P|F|W message" line per item */
} fixture;

static fixture *fixture_new(void)
{
    fixture *f = bs_xcalloc(1, sizeof *f);
    f->env = test_env_new();
    f->paths = (bs_paths){
        .home = NULL,
        .config_file = bs_xstrdup(f->env->config_path),
        .dirs = {bs_xstrdup(f->env->dirs.cache), bs_xstrdup(f->env->dirs.data), bs_xstrdup(f->env->dirs.state)},
        .log_file = bs_path_join(BS_PATH_POSIX, f->env->dirs.state, "bigscreen.log"),
    };
    return f;
}

static void fixture_free(fixture *f)
{
    bs_startup_free(f->startup);
    bs_paths_free(&f->paths);
    test_env_free(f->env);
    free(f->out);
    free(f);
}

/* Writes a config whose two rules point into the temp share. */
static void write_config(fixture *f, const char *extra_rules)
{
    const char *tv = test_env_mkdir(f->env, "share/TV");
    const char *movies = test_env_mkdir(f->env, "share/Movies");
    char *toml = bs_xasprintf("%s"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\nsource = \"sonarr\"\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\nsource = \"radarr\"\n%s",
                              test_minimal_config, tv, movies, extra_rules);
    test_env_write(f->env, "config/bigscreen/config.toml", toml, 0600);
    free(toml);
}

static void run(fixture *f)
{
    bs_startup_free(f->startup);
    f->startup = bs_startup_run_blocking(&f->env->fs.port, &f->paths, f->env->config_path);
    bs_startup_run_sources(f->startup, &f->env->fs.port, &f->env->http.port);
    free(f->out);
    f->out = bs_xstrdup("");
    for (size_t i = 0; i < f->startup->report.count; i++) {
        const bs_check *c = &f->startup->report.items[i];
        char *next = bs_xasprintf("%s%c %s\n", f->out,
                                  c->status == BS_CHECK_PASS ? 'P' : c->status == BS_CHECK_FAIL ? 'F' : 'W',
                                  c->message);
        free(f->out);
        f->out = next;
    }
}

static void healthy_sources(fixture *f)
{
    fake_http *h = &f->env->http;
    fake_http_respond(h, SONARR "/system/status", 200, "{\"appName\":\"Sonarr\",\"version\":\"4.0.20.1\"}");
    fake_http_respond(h, RADARR "/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6.4.4.1\"}");
    fake_http_respond(h, SONARR "/rootfolder", 200, "[{\"id\":1,\"path\":\"/tv/\",\"accessible\":true}]");
    fake_http_respond(h, RADARR "/rootfolder", 200, "[{\"id\":1,\"path\":\"/movies\",\"accessible\":true}]");
    fake_http_respond(h, SONARR "/series", 200,
                      "[{\"id\":7,\"path\":\"/tv/Empty\",\"statistics\":{\"episodeFileCount\":0}},"
                      "{\"id\":9,\"path\":\"/tv/Bluey\",\"statistics\":{\"episodeFileCount\":3}}]");
    fake_http_respond(h, SONARR "/episodefile?seriesId=9", 200,
                      "[{\"id\":1,\"path\":\"/tv/Bluey/Season 1/Bluey - S01E01.mkv\"}]");
    fake_http_respond(h, RADARR "/movie", 200,
                      "[{\"id\":1,\"tmdbId\":1,\"title\":\"Wanted\",\"hasFile\":false,\"path\":\"/movies/Wanted\"},"
                      "{\"id\":2,\"tmdbId\":438631,\"title\":\"Dune\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/Dune (2021)/Dune.mkv\"}}]");
}

static void share_files(fixture *f)
{
    test_env_write(f->env, "share/TV/Bluey/Season 1/Bluey - S01E01.mkv", "video", 0644);
    test_env_write(f->env, "share/Movies/Dune (2021)/Dune.mkv", "video", 0644);
}

static void test_all_good(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    share_files(f);
    run(f);
    CHECK(bs_startup_ok(f->startup));
    CHECK_CONTAINS(f->out, "P Sonarr 4.0.20.1 at http://sonarr.test:8989 answered.");
    CHECK_CONTAINS(f->out, "P Radarr 6.4.4.1 at http://radarr.test:7878 answered.");
    CHECK_CONTAINS(f->out, "P Sonarr root folder /tv/ maps to ");
    CHECK_CONTAINS(f->out, "share/TV, and a sample file there is readable.");
    CHECK_CONTAINS(f->out, "share/Movies, and a sample file there is readable.");
    /* Every request was a GET under /api/v3 with the key as a header. */
    for (size_t i = 0; i < f->env->http.call_count; i++) {
        const fake_http_call *c = &f->env->http.calls[i];
        CHECK_CONTAINS(c->url, "/api/v3/");
        CHECK_NOT_CONTAINS(c->url, "apikey");
        CHECK_STR(c->api_key, strstr(c->url, "sonarr") ? "a1b2c3d4e5f60718293a4b5c6d7e8f90" : "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    }
    fixture_free(f);
}

static void test_status_sentences(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    fake_http_respond(&f->env->http, SONARR "/system/status", 401, "{\"error\":\"Unauthorized\"}");
    fake_http_fail(&f->env->http, RADARR "/system/status", BS_HTTP_TIMEOUT);
    run(f);
    CHECK(!bs_startup_ok(f->startup));
    CHECK_CONTAINS(f->out, "F Sonarr at http://sonarr.test:8989 rejected the API key. Copy the key from Sonarr's Settings > General into sonarr.api_key.");
    CHECK_CONTAINS(f->out, "F Radarr at http://radarr.test:7878 didn't answer within 10 seconds. Check radarr.url and that Radarr is running.");
    /* A source that fails its status check isn't asked anything else. */
    CHECK_NOT_CONTAINS(f->out, "root folder");
    fixture_free(f);

    f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    fake_http_fail(&f->env->http, SONARR "/system/status", BS_HTTP_CONNECT_FAILED);
    fake_http_respond(&f->env->http, RADARR "/system/status", 500, "oops");
    run(f);
    CHECK_CONTAINS(f->out, "F Can't reach Sonarr at http://sonarr.test:8989 (connection refused). Check sonarr.url and that Sonarr is running.");
    CHECK_CONTAINS(f->out, "F Radarr at http://radarr.test:7878 answered HTTP 500 to /api/v3/system/status. Check radarr.url (including any URL base) and Radarr's logs.");
    fixture_free(f);
}

static void test_wrong_app_and_bad_reply(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    fake_http_respond(&f->env->http, SONARR "/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6\"}");
    fake_http_respond(&f->env->http, RADARR "/system/status", 200, "<html>login</html>");
    run(f);
    CHECK_CONTAINS(f->out, "F sonarr.url http://sonarr.test:8989 points at Radarr, not Sonarr. Fix sonarr.url.");
    CHECK_CONTAINS(f->out, "F Radarr at http://radarr.test:7878 sent a reply to /api/v3/system/status that bigscreen doesn't understand. Check that radarr.url points at Radarr.");
    fixture_free(f);
}

static void test_unmapped_root_folder(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    share_files(f);
    fake_http_respond(&f->env->http, RADARR "/rootfolder", 200,
                      "[{\"path\":\"/movies\"},{\"path\":\"/movies-4k/\"}]");
    run(f);
    CHECK(!bs_startup_ok(f->startup));
    CHECK_CONTAINS(f->out, "F Radarr root folder /movies-4k/ has no path mapping. Run bigscreen paths on this machine.");
    CHECK_CONTAINS(f->out, "P Radarr root folder /movies maps to ");
    fixture_free(f);
}

static void test_sample_file_problems(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    /* Dune isn't on the share; Bluey is there but unreadable. */
    const char *bluey = test_env_write(f->env, "share/TV/Bluey/Season 1/Bluey - S01E01.mkv", "video", 0644);
    fake_fs_fail(&f->env->fs, bluey, EACCES);
    run(f);
    CHECK(!bs_startup_ok(f->startup));
    CHECK_CONTAINS(f->out, "F bigscreen isn't allowed to read Sonarr's sample file ");
    CHECK_CONTAINS(f->out, "Bluey - S01E01.mkv. Check its permissions on the NAS.");
    CHECK_CONTAINS(f->out, "share/Movies, but its sample file isn't there: ");
    CHECK_CONTAINS(f->out, "share/Movies/Dune (2021)/Dune.mkv. Check the [[path_map]] rule for /movies, or run bigscreen paths.");
    fixture_free(f);

    f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    share_files(f);
    char *dune = bs_path_join(BS_PATH_POSIX, f->env->root, "share/Movies/Dune (2021)/Dune.mkv");
    fake_fs_fail(&f->env->fs, dune, EIO);
    run(f);
    CHECK_CONTAINS(f->out, "F The Media Share couldn't read Radarr's sample file ");
    CHECK_CONTAINS(f->out, "(Input/output error). Check that the Media Share is mounted and healthy.");
    free(dune);
    fixture_free(f);
}

static void test_empty_root_folder_and_no_root_folders(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    fake_http_respond(&f->env->http, SONARR "/series", 200, "[]");
    fake_http_respond(&f->env->http, RADARR "/rootfolder", 200, "[]");
    run(f);
    CHECK(bs_startup_ok(f->startup));
    CHECK_CONTAINS(f->out, "P Sonarr root folder /tv/ maps to ");
    CHECK_CONTAINS(f->out, "share/TV; it has no files yet, so none was checked.");
    CHECK_CONTAINS(f->out, "W Radarr has no root folders, so there is nothing to map.");
    fixture_free(f);
}

static void test_samples_follow_windows_paths(void)
{
    fixture *f = fixture_new();
    const char *movies = test_env_mkdir(f->env, "share/Films");
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = 'D:\\Media\\Films'\nto = \"%s\"\n"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n",
                              test_minimal_config, movies, movies);
    test_env_write(f->env, "config/bigscreen/config.toml", toml, 0600);
    free(toml);
    healthy_sources(f);
    fake_http_respond(&f->env->http, SONARR "/series", 200, "[]");
    fake_http_respond(&f->env->http, RADARR "/rootfolder", 200, "[{\"path\":\"D:\\\\Media\\\\Films\\\\\"}]");
    fake_http_respond(&f->env->http, RADARR "/movie", 200,
                      "[{\"id\":3,\"tmdbId\":194,\"title\":\"Am\u00e9lie\",\"hasFile\":true,\"movieFile\":{\"path\":\"d:\\\\media\\\\films\\\\Am\\u00e9lie (2001)\\\\Am\\u00e9lie.mkv\"}}]");
    test_env_write(f->env, "share/Films/Am\xC3\xA9lie (2001)/Am\xC3\xA9lie.mkv", "video", 0644);
    run(f);
    CHECK(bs_startup_ok(f->startup));
    CHECK_CONTAINS(f->out, "P Radarr root folder D:\\Media\\Films\\ maps to ");
    CHECK_CONTAINS(f->out, "share/Films, and a sample file there is readable.");
    fixture_free(f);
}

/* The report from the first source line on (the blocking tier's lines
 * come first and aren't this file's business). */
static const char *from_sources(const fixture *f)
{
    const char *at = strstr(f->out, "P Sonarr ");
    return at ? at : f->out;
}

/* The order of the lines: each source's status, then a failed sample
 * search, then one line per root folder in the order the source lists
 * them; Sonarr before Radarr. */
static void test_the_report_has_the_source_first_then_each_root_folder_in_order(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    share_files(f);
    fake_http_respond(&f->env->http, SONARR "/rootfolder", 200, "[{\"path\":\"/tv/\"},{\"path\":\"/anime/\"}]");
    fake_http_respond(&f->env->http, RADARR "/movie", 500, "oops");
    run(f);
    char *tv = bs_path_join(BS_PATH_POSIX, f->env->root, "share/TV");
    char *movies = bs_path_join(BS_PATH_POSIX, f->env->root, "share/Movies");
    char *expected = bs_xasprintf(
        "P Sonarr 4.0.20.1 at http://sonarr.test:8989 answered.\n"
        "P Sonarr root folder /tv/ maps to %s, and a sample file there is readable.\n"
        "F Sonarr root folder /anime/ has no path mapping. Run bigscreen paths on this machine.\n"
        "P Radarr 6.4.4.1 at http://radarr.test:7878 answered.\n"
        "F Radarr at http://radarr.test:7878 answered HTTP 500 to /api/v3/movie. Check radarr.url (including any URL "
        "base) and Radarr's logs.\n"
        "P Radarr root folder /movies maps to %s.\n",
        tv, movies);
    CHECK_STR(from_sources(f), expected);
    free(expected);
    free(movies);
    free(tv);
    fixture_free(f);
}

static void test_the_requests_in_order(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    share_files(f);
    run(f);
    static const char *const expected[] = {
        SONARR "/system/status", SONARR "/rootfolder", SONARR "/series", SONARR "/episodefile?seriesId=9",
        RADARR "/system/status", RADARR "/rootfolder", RADARR "/movie",
    };
    CHECK_INT(f->env->http.call_count, sizeof expected / sizeof *expected);
    for (size_t i = 0; i < f->env->http.call_count && i < sizeof expected / sizeof *expected; i++)
        CHECK_STR(f->env->http.calls[i].url, expected[i]);
    fixture_free(f);
}

static void test_sonarr_asks_three_series_per_root_folder_at_most(void)
{
    fixture *f = fixture_new();
    write_config(f, "");
    healthy_sources(f);
    share_files(f);
    fake_http_respond(&f->env->http, SONARR "/series", 200,
                      "[{\"id\":1,\"path\":\"/tv/A\",\"statistics\":{\"episodeFileCount\":1}},"
                      "{\"id\":2,\"path\":\"/tv/B\",\"statistics\":{\"episodeFileCount\":1}},"
                      "{\"id\":3,\"path\":\"/tv/C\",\"statistics\":{\"episodeFileCount\":1}},"
                      "{\"id\":4,\"path\":\"/tv/D\",\"statistics\":{\"episodeFileCount\":1}}]");
    fake_http_respond(&f->env->http, SONARR "/episodefile*", 200, "[]");
    run(f);
    CHECK_INT(fake_http_calls_to(&f->env->http, SONARR "/episodefile"), 3);
    CHECK_INT(fake_http_calls_to(&f->env->http, SONARR "/episodefile?seriesId=4"), 0);
    CHECK_CONTAINS(f->out, "share/TV; it has no files yet, so none was checked.");
    fixture_free(f);
}

/* On a Windows host, a sample file on a UNC share that isn't on its server,
 * or whose server Windows can't sign in to, says so (the share, its server
 * or the sign-in, not the file). */
static void test_a_share_that_is_not_on_its_server_is_named(void)
{
    static const char *const sample = "\\\\Vault\\NoSuchShare\\TV\\Bluey\\Season 1\\Bluey - S01E01.mkv";
    fixture *f = fixture_new();
    fake_fs_windows(&f->env->fs, test_env_mkdir(f->env, "drives"));
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/tv\"\nto = \"//Vault/NoSuchShare/TV\"\nsource = \"sonarr\"\n",
                              test_minimal_config);
    test_env_write(f->env, "config/bigscreen/config.toml", toml, 0600);
    free(toml);
    healthy_sources(f);
    fake_fs_fail(&f->env->fs, "//Vault/NoSuchShare", ENOENT);
    run(f);
    char *line = bs_xasprintf("F Sonarr's sample file %s isn't there (share \"NoSuchShare\" not found on Vault).\n",
                              sample);
    CHECK_CONTAINS(f->out, line);
    free(line);
    fixture_free(f);

    f = fixture_new();
    fake_fs_windows(&f->env->fs, test_env_mkdir(f->env, "drives"));
    toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/tv\"\nto = \"//Vault/NoSuchShare/TV\"\nsource = \"sonarr\"\n",
                        test_minimal_config);
    test_env_write(f->env, "config/bigscreen/config.toml", toml, 0600);
    free(toml);
    healthy_sources(f);
    fake_fs_fail(&f->env->fs, "//Vault/NoSuchShare", BS_FS_ESIGNIN);
    run(f);
    line = bs_xasprintf("F Sonarr's sample file %s can't be opened (Windows couldn't sign in to Vault). Check the "
                        "credentials Windows has saved for Vault (Credential Manager).\n",
                        sample);
    CHECK_CONTAINS(f->out, line);
    free(line);
    fixture_free(f);
}

static void test_bad_config_skips_sources(void)
{
    fixture *f = fixture_new();
    test_env_write(f->env, "config/bigscreen/config.toml", "[sonarr\n", 0600);
    run(f);
    CHECK_INT(f->env->http.call_count, 0);
    fixture_free(f);
}

int main(void)
{
    RUN(test_all_good);
    RUN(test_status_sentences);
    RUN(test_wrong_app_and_bad_reply);
    RUN(test_unmapped_root_folder);
    RUN(test_sample_file_problems);
    RUN(test_empty_root_folder_and_no_root_folders);
    RUN(test_samples_follow_windows_paths);
    RUN(test_bad_config_skips_sources);
    RUN(test_the_report_has_the_source_first_then_each_root_folder_in_order);
    RUN(test_the_requests_in_order);
    RUN(test_sonarr_asks_three_series_per_root_folder_at_most);
    RUN(test_a_share_that_is_not_on_its_server_is_named);
    return test_report();
}
