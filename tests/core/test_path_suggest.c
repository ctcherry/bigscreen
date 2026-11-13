/*
 * `bigscreen paths` suggestions (path_suggest.c) with a fake share roots
 * list standing in for share_roots_os.h: the as-is check, merging by UNC,
 * the order, one breadth-first search across roots under the cap, an
 * unreachable root reported once, and the drive comment's label.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/path_suggest.h"
#include "core/tunables.h"
#include "harness.h"

#define SONARR "http://sonarr.test:8989/api/v3"
#define RADARR "http://radarr.test:7878/api/v3"

/* Healthy sources whose root folders are `tv` and `movies`, with one
 * sample file each: <tv>/Bluey/Season 1/Bluey - S01E01.mkv and
 * <movies>/Dune (2021)/Dune.mkv. */
static const bs_config *sources(test_env *env, const char *tv, const char *movies)
{
    fake_http *h = &env->http;
    fake_http_respond(h, SONARR "/system/status", 200, "{\"appName\":\"Sonarr\",\"version\":\"4.0.20.1\"}");
    fake_http_respond(h, RADARR "/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6.4.4.1\"}");
    char *body = bs_xasprintf("[{\"id\":1,\"path\":\"%s\"}]", tv);
    fake_http_respond(h, SONARR "/rootfolder", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":1,\"path\":\"%s\"}]", movies);
    fake_http_respond(h, RADARR "/rootfolder", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":9,\"path\":\"%s/Bluey\",\"statistics\":{\"episodeFileCount\":3}}]", tv);
    fake_http_respond(h, SONARR "/series", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":1,\"path\":\"%s/Bluey/Season 1/Bluey - S01E01.mkv\"}]", tv);
    fake_http_respond(h, SONARR "/episodefile?seriesId=9", 200, body);
    free(body);
    body = bs_xasprintf("[{\"id\":2,\"tmdbId\":438631,\"title\":\"Dune\",\"hasFile\":true,"
                        "\"movieFile\":{\"path\":\"%s/Dune (2021)/Dune.mkv\"}}]",
                        movies);
    fake_http_respond(h, RADARR "/movie", 200, body);
    free(body);
    return test_env_load_config(env, test_minimal_config)->config;
}

static const bs_path_suggestion *item(const bs_path_suggestions *s, bs_source_scope source)
{
    for (size_t i = 0; i < s->count; i++)
        if (s->items[i].source == source)
            return &s->items[i];
    return NULL;
}

/* "Z: = //nas/media, //nas/tv": the merged roots in order. Free it. */
static char *searched(const bs_path_suggestions *s)
{
    char *list = bs_xstrdup("");
    for (size_t i = 0; i < s->searched.count; i++) {
        const bs_share_root *r = &s->searched.items[i];
        char *next = r->label ? bs_xasprintf("%s%s%s = %s", list, i ? ", " : "", r->label, r->path)
                              : bs_xasprintf("%s%s%s", list, i ? ", " : "", r->path);
        free(list);
        list = next;
    }
    return list;
}

static void test_as_is_needs_no_rule(void)
{
    test_env *env = test_env_new();
    /* Sonarr's root folder is a real folder here, sample file and all;
     * Radarr's is only on the share. */
    test_env_write(env, "local/tv/Bluey/Season 1/Bluey - S01E01.mkv", "video", 0644);
    char *tv = bs_path_join(BS_PATH_POSIX, env->root, "local/tv");
    test_env_write(env, "share/nas/Movies/Dune (2021)/Dune.mkv", "video", 0644);
    const bs_config *config = sources(env, tv, "/movies");
    bs_share_roots roots = {0};
    bs_share_roots_add(&roots, BS_SHARE_ROOT_FOLDER, env->share_dir, NULL);
    bs_path_suggestions *s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 0);
    const bs_path_suggestion *sonarr = item(s, BS_SOURCE_SONARR), *radarr = item(s, BS_SOURCE_RADARR);
    CHECK(sonarr && sonarr->as_is);
    CHECK_STR(sonarr ? sonarr->to : "", tv);
    CHECK(radarr && !radarr->as_is);
    char *movies = bs_path_join(BS_PATH_POSIX, env->share_dir, "nas/Movies");
    CHECK_STR(radarr && radarr->to ? radarr->to : "", movies);
    free(movies);
    bs_path_suggestions_free(s);

    /* A root folder with no files yet: the folder itself is the check. */
    test_env_mkdir(env, "local/anime");
    char *anime = bs_path_join(BS_PATH_POSIX, env->root, "local/anime");
    char *body = bs_xasprintf("[{\"id\":1,\"path\":\"%s/\"}]", anime);
    fake_http_respond(&env->http, SONARR "/rootfolder", 200, body);
    fake_http_respond(&env->http, SONARR "/series", 200, "[]");
    s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    sonarr = item(s, BS_SOURCE_SONARR);
    CHECK(sonarr && sonarr->as_is && !sonarr->sample);
    CHECK_STR(sonarr ? sonarr->to : "", anime);
    bs_path_suggestions_free(s);
    free(body);
    free(anime);
    bs_share_roots_clear(&roots);
    free(tv);
    test_env_free(env);
}

static void test_roots_merge_by_unc_in_order(void)
{
    test_env *env = test_env_new();
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    const bs_config *config = sources(env, "/tv", "/movies");
    /* As the platform might list them: host shares, remembered and
     * connected drives, with the same share more than once. */
    bs_share_roots roots = {0};
    bs_share_roots_add(&roots, BS_SHARE_ROOT_HOST_SHARE, "//nas/tv", NULL);
    bs_share_roots_add(&roots, BS_SHARE_ROOT_REMEMBERED, "//nas/old", "Y:");
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//nas/media", "Z:");
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//nas/music/", "M:");
    bs_share_roots_add(&roots, BS_SHARE_ROOT_HOST_SHARE, "//NAS/Media", NULL); /* Z: on the host */
    bs_share_roots_add(&roots, BS_SHARE_ROOT_REMEMBERED, "//nas/media", "Z:"); /* also remembered */
    bs_share_roots_add(&roots, BS_SHARE_ROOT_HOST_SHARE, "//nas/music", NULL);
    bs_share_roots_add(&roots, BS_SHARE_ROOT_HOST_SHARE, "//nas/backup", NULL);
    test_env_mkdir(env, "drives/UNC/nas/tv");
    test_env_mkdir(env, "drives/UNC/nas/old");
    test_env_mkdir(env, "drives/UNC/nas/media");
    test_env_mkdir(env, "drives/UNC/nas/music");
    test_env_mkdir(env, "drives/UNC/nas/backup");
    bs_path_suggestions *s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    char *list = searched(s);
    CHECK_STR(list, "M: = //nas/music, Z: = //nas/media, Y: = //nas/old, //nas/tv, //nas/backup");
    free(list);
    CHECK_INT(s->problems.count, 0);
    bs_path_suggestions_free(s);

    /* --share-root Z: is the drive's root, not its current folder. */
    bs_share_roots_clear(&roots);
    bs_share_roots_add(&roots, BS_SHARE_ROOT_FOLDER, "D:", NULL);
    test_env_mkdir(env, "drives/D");
    s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    list = searched(s);
    CHECK_STR(list, "D:/");
    free(list);
    CHECK_INT(s->problems.count, 0);
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);
    test_env_free(env);
}

static void test_one_search_across_roots(void)
{
    test_env *env = test_env_new();
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    const bs_config *config = sources(env, "/tv", "/movies");
    /* The TV sample is deep on the first root and shallow on the third:
     * the shallowest wins across roots, whatever their order. Movies are
     * only on the host share. */
    test_env_write(env, "drives/UNC/nas/archive/old/stuff/TV/Bluey/Season 1/Bluey - S01E01.mkv", "v", 0644);
    test_env_write(env, "drives/UNC/nas/media/TV/Bluey/Season 1/Bluey - S01E01.mkv", "v", 0644);
    test_env_write(env, "drives/UNC/nas/films/Movies/Dune (2021)/Dune.mkv", "v", 0644);
    bs_share_roots roots = {0};
    bs_share_roots_add(&roots, BS_SHARE_ROOT_HOST_SHARE, "//nas/films", NULL);
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//nas/media", "Z:");
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//nas/archive", "A:");
    bs_path_suggestions *s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 0);
    CHECK(!s->search_cut_short);
    const bs_path_suggestion *sonarr = item(s, BS_SOURCE_SONARR), *radarr = item(s, BS_SOURCE_RADARR);
    CHECK_STR(sonarr && sonarr->to ? sonarr->to : "", "//nas/media/TV");
    /* The drive comment: found through Z:. */
    CHECK_STR(sonarr && sonarr->drive ? sonarr->drive : "", "Z:");
    CHECK_STR(radarr && radarr->to ? radarr->to : "", "//nas/films/Movies");
    CHECK(radarr && !radarr->drive);
    CHECK(sonarr && !sonarr->as_is && radarr && !radarr->as_is);
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);
    test_env_free(env);
}

/* Roots bigscreen found itself (drives, host shares) that can't be opened
 * are skipped with a note, never a problem: a host lists shares the
 * account can't read. */
static void test_found_roots_that_cannot_be_opened_are_skipped(void)
{
    test_env *env = test_env_new();
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    const bs_config *config = sources(env, "/tv", "/movies");
    test_env_write(env, "drives/UNC/nas/media/TV/Bluey/Season 1/Bluey - S01E01.mkv", "v", 0644);
    test_env_write(env, "drives/UNC/nas/media/Movies/Dune (2021)/Dune.mkv", "v", 0644);
    fake_fs_fail(&env->fs, "//nas/gone", EHOSTUNREACH);
    bs_share_roots roots = {0};
    bs_share_roots_add(&roots, BS_SHARE_ROOT_REMEMBERED, "//nas/gone", "Y:");
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//nas/media", "Z:");
    bs_share_roots_add(&roots, BS_SHARE_ROOT_HOST_SHARE, "//nas/missing", NULL);
    fake_fs_fail(&env->fs, "//nas/private", EACCES);
    bs_share_roots_add(&roots, BS_SHARE_ROOT_HOST_SHARE, "//nas/private", NULL);
    bs_path_suggestions *s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 0);
    CHECK_INT(s->skipped.count, 3);
    if (s->skipped.count == 3) {
        CHECK_CONTAINS(s->skipped.items[0], "Y: (\\\\nas\\gone) skipped: can't be reached (");
        CHECK_CONTAINS(s->skipped.items[0], "can't be reached (server nas not found or not answering).");
        /* A share the server doesn't have (Windows' ERROR_BAD_NET_NAME). */
        CHECK_STR(s->skipped.items[1], "\\\\nas\\missing skipped: isn't there (share \"missing\" not found on nas).");
        CHECK_STR(s->skipped.items[2], "\\\\nas\\private skipped: can't be opened (permission denied).");
    }
    /* The rest are still searched. */
    const bs_path_suggestion *sonarr = item(s, BS_SOURCE_SONARR), *radarr = item(s, BS_SOURCE_RADARR);
    CHECK_STR(sonarr && sonarr->to ? sonarr->to : "", "//nas/media/TV");
    CHECK_STR(radarr && radarr->to ? radarr->to : "", "//nas/media/Movies");
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);

    /* No root at all: one sentence saying what to pass. */
    s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 1);
    if (s->problems.count)
        CHECK_CONTAINS(s->problems.items[0], "No mapped drive or share was found to search.");
    bs_path_suggestions_free(s);

    /* A --share-root that doesn't exist keeps its own sentence. */
    bs_share_roots_add(&roots, BS_SHARE_ROOT_FOLDER, "D:/Media", NULL);
    roots.items[0].given = true;
    s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 1);
    CHECK_INT(s->skipped.count, 0);
    if (s->problems.count)
        CHECK_CONTAINS(s->problems.items[0], "The share root D:\\Media doesn't exist. Pass the drive or share");
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);

    /* A share the admin named that the server doesn't have says so, not
     * "can't be reached" (winbox: --share-root \\Vault\NoSuchShare). */
    bs_share_roots_add(&roots, BS_SHARE_ROOT_FOLDER, "//Vault/NoSuchShare", NULL);
    roots.items[0].given = true;
    s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 1);
    if (s->problems.count)
        CHECK_CONTAINS(s->problems.items[0], "The share root \\\\Vault\\NoSuchShare isn't there (share "
                                             "\"NoSuchShare\" not found on Vault). Pass the drive or share");
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);

    /* A failed sign-in names the server and the fix. */
    fake_fs_fail(&env->fs, "//nas/locked", BS_FS_ESIGNIN);
    bs_share_roots_add(&roots, BS_SHARE_ROOT_FOLDER, "//nas/locked", NULL);
    roots.items[0].given = true;
    s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 1);
    if (s->problems.count)
        CHECK_STR(s->problems.items[0], "The share root \\\\nas\\locked can't be opened (Windows couldn't sign in "
                                        "to nas). Check the credentials Windows has saved for nas (Credential Manager).");
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);

    /* So does a mapped drive the admin named (--share-root Y:). */
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//nas/gone", "Y:");
    roots.items[0].given = true;
    s = bs_path_suggest(config, &env->fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 1);
    CHECK_INT(s->skipped.count, 0);
    if (s->problems.count)
        CHECK_CONTAINS(s->problems.items[0], "Y: (\\\\nas\\gone) can't be reached (");
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);
    test_env_free(env);
}

/* ---- A virtual tree for the cap: every folder holds ten more ------------- */

typedef struct tree_fs {
    bs_fs_port port;
    size_t listed[2];  /* list_subdirs calls under //a/s and //b/s */
    const char *broken; /* listing this root fails with EACCES */
} tree_fs;

static int tree_stat(void *self, const char *path, bs_fs_stat *out)
{
    (void)self;
    /* Every folder exists; no file does. */
    if (strstr(path, ".mkv"))
        return ENOENT;
    *out = (bs_fs_stat){.is_dir = true};
    return 0;
}

static int tree_list(void *self, const char *path, char ***names, size_t *count)
{
    tree_fs *fs = self;
    *names = NULL;
    *count = 0;
    if (fs->broken && strcmp(path, fs->broken) == 0)
        return EACCES;
    fs->listed[strncmp(path, "//a/", 4) == 0 ? 0 : 1]++;
    *names = bs_xmalloc(10 * sizeof **names);
    for (int i = 0; i < 10; i++)
        (*names)[i] = bs_xasprintf("d%d", i);
    *count = 10;
    return 0;
}

static void test_one_cap_for_every_root(void)
{
    test_env *env = test_env_new();
    const bs_config *config = sources(env, "/tv", "/movies");
    tree_fs fs = {.port = {.stat = tree_stat, .list_subdirs = tree_list, .path_style = BS_PATH_WINDOWS}};
    fs.port.self = &fs;
    bs_share_roots roots = {0};
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//a/s", "A:");
    bs_share_roots_add(&roots, BS_SHARE_ROOT_DRIVE, "//b/s", "B:");
    bs_path_suggestions *s = bs_path_suggest(config, &fs.port, &env->http.port, &roots);
    CHECK(s->search_cut_short);
    /* Both roots searched, level by level, and the cap counts them together. */
    CHECK_INT(fs.listed[0] + fs.listed[1], BS_PATHS_SEARCH_MAX_DIRS);
    CHECK(fs.listed[0] > 0 && fs.listed[1] > 0);
    CHECK_INT(s->problems.count, 0);
    bs_path_suggestions_free(s);

    /* A found root that opens but can't be listed: one skip note, and the
     * other root is still searched. */
    fs = (tree_fs){.port = fs.port, .broken = "//a/s"};
    fs.port.self = &fs;
    s = bs_path_suggest(config, &fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 0);
    CHECK_INT(s->skipped.count, 1);
    if (s->skipped.count)
        CHECK_CONTAINS(s->skipped.items[0], "A: (\\\\a\\s) skipped: can't be opened (");
    CHECK_INT(fs.listed[0], 0);
    CHECK(fs.listed[1] > 0);
    bs_path_suggestions_free(s);

    /* The same root named with --share-root: a problem. */
    roots.items[0].given = true;
    fs = (tree_fs){.port = fs.port, .broken = "//a/s"};
    fs.port.self = &fs;
    s = bs_path_suggest(config, &fs.port, &env->http.port, &roots);
    CHECK_INT(s->problems.count, 1);
    CHECK_INT(s->skipped.count, 0);
    if (s->problems.count)
        CHECK_CONTAINS(s->problems.items[0], "A: (\\\\a\\s) can't be opened (");
    bs_path_suggestions_free(s);
    bs_share_roots_clear(&roots);
    test_env_free(env);
}

static void test_host_first_label(void)
{
    const char *cases[][2] = {{"vault.lan", "vault"}, {"Vault", "Vault"}, {"nas.home.arpa.", "nas"}};
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        char *label = bs_host_first_label(cases[i][0]);
        CHECK_STR(label ? label : "(null)", cases[i][1]);
        free(label);
    }
    CHECK(bs_host_first_label("") == NULL);
    CHECK(bs_host_first_label(".lan") == NULL);
    CHECK(bs_host_first_label(NULL) == NULL);
}

static void test_host_is_ip_literal(void)
{
    const char *ips[] = {"192.0.2.20", "10.0.0.1", "0.0.0.0", "255.255.255.255", "::1", "fe80::1"};
    for (size_t i = 0; i < sizeof ips / sizeof *ips; i++)
        CHECK_AT(bs_host_is_ip_literal(ips[i]), __FILE__, __LINE__, "%s", ips[i]);
    const char *names[] = {"vault", "vault.lan", "1.2.3", "1.2.3.4.5", "256.1.1.1", "1.2.3.4.", "1..2.3",
                           "192.168.1.9x", "", "localhost", "1234.1.1.1"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        CHECK_AT(!bs_host_is_ip_literal(names[i]), __FILE__, __LINE__, "%s", names[i]);
    /* CF-17: ten or more digits in a part overflowed the accumulator (UB). */
    CHECK(!bs_host_is_ip_literal("99999999999999999999.1.1.1"));
    CHECK(!bs_host_is_ip_literal("1.2.3.4294967297"));
    CHECK(!bs_host_is_ip_literal(NULL));
}

static void test_hosts_from_source_urls(void)
{
    test_env *env = test_env_new();
    const bs_config *config = test_env_load_config(env, "[sonarr]\nurl = \"http://user@NAS:8989/sonarr\"\napi_key = \"s\"\n"
                                                        "[radarr]\nurl = \"https://nas\"\napi_key = \"r\"\n")
                                  ->config;
    bs_ptr_list hosts = {0};
    bs_path_suggest_hosts(config, &hosts);
    CHECK_INT(hosts.count, 1);
    if (hosts.count)
        CHECK_STR(hosts.items[0], "NAS");
    bs_ptr_list_clear(&hosts, free);
    test_env_free(env);

    env = test_env_new();
    config = test_env_load_config(env, "[sonarr]\nurl = \"http://localhost:8989\"\napi_key = \"s\"\n"
                                       "[radarr]\nurl = \"http://192.168.1.5:7878\"\napi_key = \"r\"\n")
                 ->config;
    bs_path_suggest_hosts(config, &hosts);
    CHECK_INT(hosts.count, 2);
    if (hosts.count == 2) {
        CHECK_STR(hosts.items[0], "localhost");
        CHECK_STR(hosts.items[1], "192.168.1.5");
    }
    bs_ptr_list_clear(&hosts, free);
    test_env_free(env);
}

int main(void)
{
    RUN(test_as_is_needs_no_rule);
    RUN(test_roots_merge_by_unc_in_order);
    RUN(test_one_search_across_roots);
    RUN(test_found_roots_that_cannot_be_opened_are_skipped);
    RUN(test_host_first_label);
    RUN(test_host_is_ip_literal);
    RUN(test_one_cap_for_every_root);
    RUN(test_hosts_from_source_urls);
    return test_report();
}
