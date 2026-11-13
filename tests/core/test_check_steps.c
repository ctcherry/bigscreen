/*
 * The start-up source check's steps (core/check_steps.h) alone: hand-made
 * HTTP answers, probe answers and catalog paths in; what to start next and
 * the findings (status, --check line, Notice) out. No core, no ports.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/check_steps.h"

#define SONARR "http://sonarr.test:8989/api/v3"
#define RADARR "http://radarr.test:7878/api/v3"

/* A writable string (the config's fields are char *). */
#define S(text) ((char[]){text})

static bs_path_rule rules[] = {
    {.from = S("/tv"), .to = S("/share/TV"), .source = BS_SOURCE_SONARR},
    {.from = S("/movies"), .to = S("/share/Movies"), .source = BS_SOURCE_RADARR},
    {.from = S("/kids"), .to = S("/share/Kids"), .source = BS_SOURCE_RADARR},
};

static bs_config config = {
    .sonarr = {.url = S("http://sonarr.test:8989"), .api_key = S("sonarr-key")},
    .radarr = {.url = S("http://radarr.test:7878"), .api_key = S("radarr-key")},
    .path_map = rules,
    .path_map_count = 3,
};

/* ---- What the steps found -------------------------------------------------- */

typedef struct found {
    bs_check_finding_kind kind;
    bs_check_status status;
    size_t folder;
    char *report, *notice, *key;
} found;

typedef struct findings {
    found items[16];
    size_t count;
} findings;

static void collect(void *ctx, const bs_check_finding *f)
{
    findings *list = ctx;
    if (list->count >= 16)
        return;
    list->items[list->count++] = (found){.kind = f->kind,
                                         .status = f->status,
                                         .folder = f->folder,
                                         .report = bs_xstrdup(f->report),
                                         .notice = f->notice ? bs_xstrdup(f->notice) : NULL,
                                         .key = bs_xstrdup(f->report_key)};
}

static void findings_clear(findings *list)
{
    for (size_t i = 0; i < list->count; i++) {
        free(list->items[i].report);
        free(list->items[i].notice);
        free(list->items[i].key);
    }
    list->count = 0;
}

/* ---- Answers ------------------------------------------------------------------ */

static void answer(bs_check_steps *s, long status, const char *body)
{
    bs_http_response res = {.outcome = BS_HTTP_OK, .status = status, .body = bs_xstrdup(body), .body_len = strlen(body)};
    bs_check_steps_on_http(s, &res);
    bs_http_response_clear(&res);
}

/* Expects a GET of `url` next, and frees the want. */
static void expect_get(bs_check_steps *s, const char *url)
{
    bs_check_want w = bs_check_steps_next(s);
    CHECK_INT(w.kind, BS_CHECK_WANT_HTTP);
    CHECK_STR(w.url, url);
    free(w.url);
}

static void probe(bs_check_steps *s, size_t folder, int err)
{
    bs_check_steps_on_probe(s, folder, &(bs_check_probe_answer){.err = err, .share_up = true});
}

#define STATUS_SONARR "{\"appName\":\"Sonarr\",\"version\":\"4.0.20.1\"}"
#define STATUS_RADARR "{\"appName\":\"Radarr\",\"version\":\"6.4.4.1\"}"

static void test_the_steps_ask_status_then_root_folders_then_the_samples(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_SONARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    bs_check_want w = bs_check_steps_next(s);
    CHECK_INT(w.kind, BS_CHECK_WANT_HTTP);
    CHECK_STR(w.url, SONARR "/system/status");
    CHECK_STR(w.api_key, "sonarr-key");
    CHECK_INT(w.timeout_ms, 10000);
    free(w.url);
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING); /* one GET out at a time */
    answer(s, 200, STATUS_SONARR);
    expect_get(s, SONARR "/rootfolder");
    answer(s, 200, "[{\"path\":\"/tv\"}]");
    expect_get(s, SONARR "/series");
    answer(s, 200, "[{\"id\":9,\"path\":\"/tv/Bluey\"}]");
    expect_get(s, SONARR "/episodefile?seriesId=9");
    answer(s, 200, "[{\"id\":1,\"path\":\"/tv/Bluey/1.mkv\"}]");
    w = bs_check_steps_next(s);
    CHECK_INT(w.kind, BS_CHECK_WANT_PROBE);
    CHECK_INT(w.folder, 0);
    CHECK_STR(w.path, "/share/TV/Bluey/1.mkv");
    CHECK_STR(w.share_root, "/share/TV");
    CHECK(!bs_check_steps_done(s));
    probe(s, 0, 0);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK_INT(got.count, 2);
    CHECK_INT(got.items[0].kind, BS_CHECK_FINDING_SOURCE);
    CHECK_INT(got.items[0].status, BS_CHECK_PASS);
    CHECK_STR(got.items[0].key, "sonarr");
    CHECK_STR(got.items[0].report, "Sonarr 4.0.20.1 at http://sonarr.test:8989 answered.");
    CHECK(got.items[0].notice == NULL);
    CHECK_INT(got.items[1].kind, BS_CHECK_FINDING_SAMPLE);
    CHECK_STR(got.items[1].key, "path_map");
    CHECK_STR(got.items[1].report, "Sonarr root folder /tv maps to /share/TV, and a sample file there is readable.");
    CHECK(got.items[1].notice == NULL);
    bs_check_steps_free(s);
    findings_clear(&got);
}

static void test_a_failed_status_ends_the_check_with_one_finding(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_SONARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    expect_get(s, SONARR "/system/status");
    answer(s, 401, "{}");
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(got.count, 1);
    CHECK_INT(got.items[0].kind, BS_CHECK_FINDING_SOURCE);
    CHECK_INT(got.items[0].status, BS_CHECK_FAIL);
    static const char *const sentence = "Sonarr at http://sonarr.test:8989 rejected the API key. Copy the key from "
                                        "Sonarr's Settings > General into sonarr.api_key.";
    CHECK_STR(got.items[0].report, sentence);
    CHECK_STR(got.items[0].notice, sentence);
    bs_check_steps_free(s);
    findings_clear(&got);
}

static void test_the_wrong_app_is_a_failure_that_names_the_url(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_SONARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    expect_get(s, SONARR "/system/status");
    answer(s, 200, STATUS_RADARR);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(got.count, 1);
    CHECK_INT(got.items[0].status, BS_CHECK_FAIL);
    CHECK_STR(got.items[0].report, "sonarr.url http://sonarr.test:8989 points at Radarr, not Sonarr. Fix sonarr.url.");
    CHECK_STR(got.items[0].notice, got.items[0].report);
    bs_check_steps_free(s);
    findings_clear(&got);
}

static void test_no_root_folders_is_a_warning_and_the_end(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_RADARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    expect_get(s, RADARR "/system/status");
    answer(s, 200, STATUS_RADARR);
    expect_get(s, RADARR "/rootfolder");
    answer(s, 200, "[]");
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(got.count, 2);
    CHECK_INT(got.items[1].kind, BS_CHECK_FINDING_ROOT_FOLDERS);
    CHECK_INT(got.items[1].status, BS_CHECK_WARN);
    CHECK_STR(got.items[1].key, "radarr");
    CHECK_STR(got.items[1].report, "Radarr has no root folders, so there is nothing to map. Add one in Radarr's "
                                   "Settings > Media Management.");
    CHECK_STR(got.items[1].notice, got.items[1].report);
    bs_check_steps_free(s);
    findings_clear(&got);
}

static void test_an_unmapped_folder_is_found_as_soon_as_the_folders_are_in(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_SONARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    expect_get(s, SONARR "/system/status");
    answer(s, 200, STATUS_SONARR);
    expect_get(s, SONARR "/rootfolder");
    answer(s, 200, "[{\"path\":\"/tv\"},{\"path\":\"/anime/\"}]");
    /* Before anything else is asked. */
    CHECK_INT(got.count, 2);
    CHECK_INT(got.items[1].kind, BS_CHECK_FINDING_FOLDER);
    CHECK_INT(got.items[1].status, BS_CHECK_FAIL);
    CHECK_INT(got.items[1].folder, 1);
    CHECK_STR(got.items[1].key, "path_map");
    CHECK_STR(got.items[1].report, "Sonarr root folder /anime/ has no path mapping. Run bigscreen paths on this machine.");
    CHECK_STR(got.items[1].notice, got.items[1].report);
    expect_get(s, SONARR "/series");
    answer(s, 200, "[]");
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(got.count, 3); /* /tv has no files; /anime isn't found again */
    CHECK_STR(got.items[2].report, "Sonarr root folder /tv maps to /share/TV; it has no files yet, so none was checked.");
    bs_check_steps_free(s);
    findings_clear(&got);
}

static void test_a_failed_sample_search_still_says_where_each_folder_maps(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_RADARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    expect_get(s, RADARR "/system/status");
    answer(s, 200, STATUS_RADARR);
    expect_get(s, RADARR "/rootfolder");
    answer(s, 200, "[{\"path\":\"/movies\"},{\"path\":\"/kids\"}]");
    bs_check_want w = bs_check_steps_next(s);
    CHECK_STR(w.url, RADARR "/movie");
    CHECK_INT(w.timeout_ms, 120000);
    free(w.url);
    answer(s, 500, "oops");
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(got.count, 4);
    CHECK_INT(got.items[1].kind, BS_CHECK_FINDING_SOURCE);
    CHECK_STR(got.items[1].report, "Radarr at http://radarr.test:7878 answered HTTP 500 to /api/v3/movie. Check "
                                   "radarr.url (including any URL base) and Radarr's logs.");
    CHECK_INT(got.items[2].kind, BS_CHECK_FINDING_FOLDER);
    CHECK_INT(got.items[2].status, BS_CHECK_PASS);
    CHECK_STR(got.items[2].report, "Radarr root folder /movies maps to /share/Movies.");
    CHECK(got.items[2].notice == NULL);
    CHECK_STR(got.items[3].report, "Radarr root folder /kids maps to /share/Kids.");
    bs_check_steps_free(s);
    findings_clear(&got);

    /* A body that isn't the JSON expected is the same, with its sentence. */
    s = bs_check_steps_new(BS_RADARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    expect_get(s, RADARR "/system/status");
    answer(s, 200, STATUS_RADARR);
    expect_get(s, RADARR "/rootfolder");
    answer(s, 200, "[{\"path\":\"/movies\"}]");
    expect_get(s, RADARR "/movie");
    answer(s, 200, "<html>login</html>");
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK_INT(got.count, 3);
    CHECK_STR(got.items[1].report, "Radarr at http://radarr.test:7878 sent a reply to /api/v3/movie that bigscreen "
                                   "doesn't understand. Check that radarr.url points at Radarr.");
    bs_check_steps_free(s);
    findings_clear(&got);
}

static void test_probes_are_handed_out_one_per_call_in_folder_order(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_RADARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got);
    expect_get(s, RADARR "/system/status");
    answer(s, 200, STATUS_RADARR);
    expect_get(s, RADARR "/rootfolder");
    answer(s, 200, "[{\"path\":\"/movies\"},{\"path\":\"/kids\"}]");
    expect_get(s, RADARR "/movie");
    answer(s, 200,
           "[{\"id\":1,\"tmdbId\":1,\"title\":\"A\",\"hasFile\":true,\"movieFile\":{\"path\":\"/kids/A/A.mkv\"}},"
           "{\"id\":2,\"tmdbId\":2,\"title\":\"B\",\"hasFile\":true,\"movieFile\":{\"path\":\"/movies/B/B.mkv\"}}]");
    bs_check_want w = bs_check_steps_next(s);
    CHECK_INT(w.kind, BS_CHECK_WANT_PROBE);
    CHECK_INT(w.folder, 0);
    CHECK_STR(w.path, "/share/Movies/B/B.mkv");
    w = bs_check_steps_next(s);
    CHECK_INT(w.kind, BS_CHECK_WANT_PROBE);
    CHECK_INT(w.folder, 1);
    CHECK_STR(w.path, "/share/Kids/A/A.mkv");
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK(!bs_check_steps_done(s)); /* two probes out */
    probe(s, 1, 0);
    CHECK(!bs_check_steps_done(s));
    probe(s, 0, ENOENT);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(got.count, 3);
    CHECK_INT(got.items[1].folder, 1);
    CHECK_INT(got.items[1].status, BS_CHECK_PASS);
    CHECK_INT(got.items[2].folder, 0);
    CHECK_INT(got.items[2].status, BS_CHECK_FAIL);
    bs_check_steps_free(s);
    findings_clear(&got);
}

static void test_from_the_catalog_the_steps_wait_for_paths_and_ask_the_source_nothing_more(void)
{
    findings got = {0};
    bs_check_steps *s = bs_check_steps_new(BS_RADARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_CATALOG, collect, &got);
    expect_get(s, RADARR "/system/status");
    answer(s, 200, STATUS_RADARR);
    expect_get(s, RADARR "/rootfolder");
    answer(s, 200, "[{\"path\":\"/movies\"},{\"path\":\"/kids\"}]");
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_CATALOG);
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING); /* asked once */
    CHECK(!bs_check_steps_done(s));
    char *paths[] = {S("/elsewhere/X.mkv"), S("/movies/B/B.mkv"), S("/movies/C/C.mkv")};
    bs_check_steps_on_catalog_paths(s, paths, 3);
    bs_check_want w = bs_check_steps_next(s);
    CHECK_INT(w.kind, BS_CHECK_WANT_PROBE);
    CHECK_STR(w.path, "/share/Movies/B/B.mkv");
    probe(s, 0, 0);
    CHECK_INT(bs_check_steps_next(s).kind, BS_CHECK_WANT_NOTHING);
    CHECK(bs_check_steps_done(s));
    CHECK_INT(got.count, 3);
    CHECK_STR(got.items[1].report, "Radarr root folder /movies maps to /share/Movies, and a sample file there is readable.");
    CHECK_STR(got.items[2].report, "Radarr root folder /kids maps to /share/Kids; it has no files yet, so none was checked.");
    bs_check_steps_free(s);
    findings_clear(&got);
}

/* A driver that answers inside its "start", as the test fakes do, and
 * calls next again from there. */
typedef struct eager {
    bs_check_steps *steps;
    char *urls[16];
    size_t count;
} eager;

static const char *body_for(const char *url)
{
    if (strstr(url, "/system/status"))
        return STATUS_SONARR;
    if (strstr(url, "/rootfolder"))
        return "[{\"path\":\"/tv\"}]";
    if (strstr(url, "/series"))
        return "[{\"id\":9,\"path\":\"/tv/Bluey\"},{\"id\":10,\"path\":\"/tv/Kids\"}]";
    if (strstr(url, "seriesId=9"))
        return "[]";
    return "[{\"id\":1,\"path\":\"/tv/Kids/1.mkv\"}]";
}

static void pump(eager *e)
{
    for (;;) {
        bs_check_want w = bs_check_steps_next(e->steps);
        if (w.kind == BS_CHECK_WANT_HTTP) {
            if (e->count < 16)
                e->urls[e->count++] = bs_xstrdup(w.url);
            answer(e->steps, 200, body_for(w.url)); /* inside the start */
            free(w.url);
            pump(e); /* and next again from there */
        } else if (w.kind == BS_CHECK_WANT_PROBE) {
            probe(e->steps, w.folder, 0);
            pump(e);
        } else {
            return;
        }
    }
}

static void test_an_answer_given_from_inside_the_start_is_safe(void)
{
    findings got = {0};
    eager e = {.steps = bs_check_steps_new(BS_SONARR, &config, BS_PATH_POSIX, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &got)};
    pump(&e);
    CHECK(bs_check_steps_done(e.steps));
    static const char *const expected[] = {SONARR "/system/status", SONARR "/rootfolder", SONARR "/series",
                                           SONARR "/episodefile?seriesId=9", SONARR "/episodefile?seriesId=10"};
    CHECK_INT(e.count, 5);
    for (size_t i = 0; i < e.count && i < 5; i++)
        CHECK_STR(e.urls[i], expected[i]);
    CHECK_INT(got.count, 2);
    CHECK_INT(got.items[1].status, BS_CHECK_PASS);
    for (size_t i = 0; i < e.count; i++)
        free(e.urls[i]);
    bs_check_steps_free(e.steps);
    findings_clear(&got);
}

/* ---- One sample file's outcome in words ---------------------------------------- */

static bs_source_client radarr_client(void) { return (bs_source_client){.kind = BS_RADARR, .name = "Radarr", .key = "radarr"}; }

static void test_every_sample_outcome_has_its_check_line_and_its_notice(void)
{
    static const char *const file = "/share/Movies/Dune/Dune.mkv";
#define DOWN "The Media Share isn't available at /share/Movies."
    static const struct {
        int err;
        bool share_up;
        bs_check_status status;
        const char *report, *notice;
        bool media_share;
    } rows[] = {
        {0, true, BS_CHECK_PASS, "Radarr root folder /movies maps to /share/Movies, and a sample file there is readable.",
         NULL, false},
        {ENOENT, true, BS_CHECK_FAIL,
         "Radarr root folder /movies maps to /share/Movies, but its sample file isn't there: "
         "/share/Movies/Dune/Dune.mkv. Check the [[path_map]] rule for /movies, or run bigscreen paths.",
         "This file isn't on the Media Share. Check the path mapping or Radarr. /share/Movies/Dune/Dune.mkv", false},
        {ENOTDIR, true, BS_CHECK_FAIL,
         "Radarr root folder /movies maps to /share/Movies, but its sample file isn't there: "
         "/share/Movies/Dune/Dune.mkv. Check the [[path_map]] rule for /movies, or run bigscreen paths.",
         "This file isn't on the Media Share. Check the path mapping or Radarr. /share/Movies/Dune/Dune.mkv", false},
        {ENOENT, false, BS_CHECK_FAIL,
         "Radarr root folder /movies maps to /share/Movies, but its sample file isn't there: "
         "/share/Movies/Dune/Dune.mkv. Check the [[path_map]] rule for /movies, or run bigscreen paths.",
         DOWN, true},
        {EACCES, true, BS_CHECK_FAIL,
         "bigscreen isn't allowed to read Radarr's sample file /share/Movies/Dune/Dune.mkv. Check its permissions on "
         "the NAS.",
         "bigscreen isn't allowed to read this file. Check its permissions on the NAS. /share/Movies/Dune/Dune.mkv", false},
        {EPERM, false, BS_CHECK_FAIL,
         "bigscreen isn't allowed to read Radarr's sample file /share/Movies/Dune/Dune.mkv. Check its permissions on "
         "the NAS.",
         DOWN, true},
        {EIO, true, BS_CHECK_FAIL,
         "The Media Share couldn't read Radarr's sample file /share/Movies/Dune/Dune.mkv (Input/output error). Check "
         "that the Media Share is mounted and healthy.",
         "The Media Share couldn't read this file. /share/Movies/Dune/Dune.mkv", false},
        {EIO, false, BS_CHECK_FAIL,
         "The Media Share couldn't read Radarr's sample file /share/Movies/Dune/Dune.mkv (Input/output error). Check "
         "that the Media Share is mounted and healthy.",
         DOWN, true},
    };
#undef DOWN
    bs_source_client c = radarr_client();
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        bs_check_finding f;
        bs_check_sample_finding(&(bs_check_sample_facts){.client = &c,
                                                         .style = BS_PATH_POSIX,
                                                         .folder_index = 2,
                                                         .folder = "/movies",
                                                         .to = "/share/Movies",
                                                         .mapped = file,
                                                         .share_root = "/share/Movies",
                                                         .err = rows[i].err,
                                                         .share_up = rows[i].share_up},
                                &f);
        CHECK_INT(f.kind, BS_CHECK_FINDING_SAMPLE);
        CHECK_INT(f.source, BS_RADARR);
        CHECK_INT(f.folder, 2);
        CHECK_STR(f.folder_path, "/movies");
        CHECK_STR(f.report_key, "path_map");
        CHECK_INT(f.status, rows[i].status);
        CHECK_INT(f.err, rows[i].err);
        CHECK_STR(f.path, file);
        CHECK_STR(f.report, rows[i].report);
        if (rows[i].notice)
            CHECK_STR(f.notice, rows[i].notice);
        else
            CHECK(f.notice == NULL);
        CHECK_INT(f.media_share, rows[i].media_share);
        bs_check_finding_clear(&f);
    }
}

static bs_check_finding unc_finding(int err, bool share_up, bool unc_share_missing)
{
    static bs_source_client c;
    c = (bs_source_client){.kind = BS_SONARR, .name = "Sonarr", .key = "sonarr"};
    bs_check_finding f;
    bs_check_sample_finding(&(bs_check_sample_facts){.client = &c,
                                                     .style = BS_PATH_WINDOWS,
                                                     .folder = "/tv",
                                                     .to = "//Vault/Public/TV",
                                                     .mapped = "//Vault/Public/TV/a.mkv",
                                                     .share_root = "//Vault/Public/TV",
                                                     .err = err,
                                                     .share_up = share_up,
                                                     .unc_share_missing = unc_share_missing},
                            &f);
    return f;
}

static void test_on_a_unc_path_sign_in_and_no_server_carry_the_hint_in_both(void)
{
    bs_check_finding f = unc_finding(BS_FS_ESIGNIN, false, false);
    CHECK_STR(f.report, "Sonarr's sample file \\\\Vault\\Public\\TV\\a.mkv can't be opened (Windows couldn't sign in to "
                        "Vault). Check the credentials Windows has saved for Vault (Credential Manager).");
    CHECK_STR(f.notice, "The Media Share isn't available at \\\\Vault\\Public\\TV. Check the credentials Windows has "
                        "saved for Vault (Credential Manager).");
    CHECK(f.media_share);
    CHECK_STR(f.path, "\\\\Vault\\Public\\TV\\a.mkv");
    bs_check_finding_clear(&f);

    f = unc_finding(EHOSTUNREACH, false, false);
    CHECK_STR(f.report, "Sonarr's sample file \\\\Vault\\Public\\TV\\a.mkv can't be reached (server Vault not found or "
                        "not answering). Check that Vault is on and on the network.");
    CHECK_STR(f.notice, "The Media Share isn't available at \\\\Vault\\Public\\TV. Check that Vault is on and on the "
                        "network.");
    CHECK(f.media_share);
    bs_check_finding_clear(&f);

    /* Even when the app's own look at the share said it answers. */
    f = unc_finding(BS_FS_ESIGNIN, true, false);
    CHECK(f.media_share);
    CHECK_STR(f.notice, "The Media Share isn't available at \\\\Vault\\Public\\TV. Check the credentials Windows has "
                        "saved for Vault (Credential Manager).");
    bs_check_finding_clear(&f);
}

static void test_a_missing_unc_share_is_named_only_when_asked(void)
{
    bs_check_finding f = unc_finding(ENOENT, false, true);
    CHECK_STR(f.report, "Sonarr's sample file \\\\Vault\\Public\\TV\\a.mkv isn't there (share \"Public\" not found on "
                        "Vault).");
    CHECK_STR(f.notice, "The Media Share isn't available at \\\\Vault\\Public\\TV.");
    bs_check_finding_clear(&f);

    f = unc_finding(ENOENT, true, false);
    CHECK_STR(f.report, "Sonarr root folder /tv maps to \\\\Vault\\Public\\TV, but its sample file isn't there: "
                        "\\\\Vault\\Public\\TV\\a.mkv. Check the [[path_map]] rule for /tv, or run bigscreen paths.");
    CHECK_STR(f.notice, "This file isn't on the Media Share. Check the path mapping or Sonarr. \\\\Vault\\Public\\TV\\a.mkv");
    CHECK(!f.media_share);
    bs_check_finding_clear(&f);
}

int main(void)
{
    RUN(test_the_steps_ask_status_then_root_folders_then_the_samples);
    RUN(test_a_failed_status_ends_the_check_with_one_finding);
    RUN(test_the_wrong_app_is_a_failure_that_names_the_url);
    RUN(test_no_root_folders_is_a_warning_and_the_end);
    RUN(test_an_unmapped_folder_is_found_as_soon_as_the_folders_are_in);
    RUN(test_a_failed_sample_search_still_says_where_each_folder_maps);
    RUN(test_probes_are_handed_out_one_per_call_in_folder_order);
    RUN(test_from_the_catalog_the_steps_wait_for_paths_and_ask_the_source_nothing_more);
    RUN(test_an_answer_given_from_inside_the_start_is_safe);
    RUN(test_every_sample_outcome_has_its_check_line_and_its_notice);
    RUN(test_on_a_unc_path_sign_in_and_no_server_carry_the_hint_in_both);
    RUN(test_a_missing_unc_share_is_named_only_when_asked);
    return test_report();
}
