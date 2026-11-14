/* Catalog Sync for Radarr: the light sync, what it shows (the grid and the
 * Movie page's information area), and Arrival in state.db (seeding,
 * downtime clamping, upgrades). catalog.db is read directly only to check
 * that each Movie's raw JSON is kept. */
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/timefmt.h"
#include "harness.h"

#define NO_ROW (-2) /* arrival_of: state.db has no row for the Movie */

static int64_t ms(const char *iso)
{
    int64_t out = 0;
    if (!bs_parse_iso8601_ms(iso, &out))
        fprintf(stderr, "bad timestamp in test: %s\n", iso);
    return out;
}

/* Starts (or restarts) the core and lets it run its startup light sync. */
static bs_core *start_and_sync(test_env *env)
{
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* A column of state.db's or catalog.db's row for `key`, as an integer:
 * NO_ROW without a row, -1 for NULL. */
static int64_t store_int(const char *path, const char *sql, const char *key)
{
    sqlite3 *db;
    int64_t out = NO_ROW;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
        sqlite3_stmt *st;
        if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st) == SQLITE_ROW)
                out = sqlite3_column_type(st, 0) == SQLITE_NULL ? -1 : sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(db);
    return out;
}

static int64_t arrival_of(test_env *env, const char *key)
{
    char *path = bs_dirs_state_db(&env->dirs);
    int64_t v = store_int(path, "SELECT arrival_ms FROM movie_arrival WHERE key = ?1", key);
    free(path);
    return v;
}

/* The raw JSON catalog.db keeps for a Movie (nothing shows it yet). */
static char *catalog_raw_json(test_env *env, const char *key)
{
    char *path = bs_dirs_catalog_db(&env->dirs);
    const char *sql = "SELECT raw_json FROM movie WHERE key = ?1";
    char *out = NULL;
    sqlite3 *db;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
        sqlite3_stmt *st;
        if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_text(st, 0))
                out = bs_xstrdup((const char *)sqlite3_column_text(st, 0));
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(db);
    free(path);
    return out;
}

static const bs_model_section *grid(bs_core *core) { return bs_model_find_section(bs_core_model(core), BS_SECTION_GRID); }

static size_t grid_count(bs_core *core)
{
    const bs_model_section *g = grid(core);
    return g ? g->item_count : 0;
}

/* The grid's poster for `key`, or NULL. */
static const bs_model_item *grid_item(bs_core *core, const char *key)
{
    const bs_model_section *g = grid(core);
    for (size_t i = 0; g && i < g->item_count; i++)
        if (strcmp(g->items[i].subject.key, key) == 0)
            return &g->items[i];
    return NULL;
}

static const char *grid_title(bs_core *core, const char *key)
{
    const bs_model_item *item = grid_item(core, key);
    return item ? item->lines[0] : NULL;
}

/* Opens the Movie page of the grid's first poster and returns its
 * information area. */
static const bs_model_info *first_movie_page(bs_core *core)
{
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_SELECT});
    return &bs_core_model(core)->info;
}

/* ---- The light sync ----------------------------------------------------- */

static void test_light_sync_fetches_every_movie_in_one_call(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/movies/m.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 604, .title = "The Matrix Reloaded", .year = 2003, .file = "/movies/r.mkv",
         .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = start_and_sync(env);
    CHECK_INT(fake_http_calls_to(&env->http, "http://radarr.test"), 1);
    for (size_t i = 0; i < env->http.call_count; i++)
        if (strncmp(env->http.calls[i].url, "http://radarr.test", 18) == 0) {
            CHECK_STR(env->http.calls[i].url, FAKE_RADARR_MOVIES_URL);
            CHECK_STR(env->http.calls[i].api_key, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
        }
    CHECK_STR(grid_title(core, "tmdb:603"), "The Matrix");
    CHECK_STR(grid_title(core, "tmdb:604"), "The Matrix Reloaded");
    test_env_free(env);
}

/* The fetch is asynchronous: the tick only starts it, the window keeps
 * working, and the answer is committed when it arrives. */
static void test_light_sync_commits_when_the_answer_arrives(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/movies/m.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 605, .title = "Heat", .year = 1995, .file = "/movies/h.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_RADARR_MOVIES_URL), 1);
    CHECK_INT(fake_http_held_to(&env->http, FAKE_RADARR_MOVIES_URL), 1);
    CHECK_INT(grid_count(core), 0);
    CHECK_INT(bs_core_next_deadline_ms(core), -1); /* nothing to tick while waiting */
    /* Actions are handled while the request is out. */
    uint64_t before = bs_core_model(core)->revision;
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_DOWN});
    CHECK(bs_core_model(core)->revision > before);
    /* Another tick doesn't start a second fetch. */
    fake_clock_advance(&env->clock, 1000);
    bs_core_tick(core);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_RADARR_MOVIES_URL), 1);
    CHECK_INT(fake_http_release(&env->http), 2); /* /movie and Sonarr's /series */
    test_open_section(core, BS_RAIL_MOVIES); /* a first launch: Home replaced "Getting your library…" */
    CHECK_INT(grid_count(core), 2);
    CHECK_STR(grid_title(core, "tmdb:605"), "Heat");
    test_env_free(env);
}

/* An answer nobody is waiting for (a stale or unknown id) changes nothing. */
static void test_an_unexpected_answer_is_ignored(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/movies/m.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    bs_core *core = test_env_start(env);
    char *json = fake_radarr_movies_json(movies, 1);
    bs_http_response res = {.outcome = BS_HTTP_OK, .status = 200, .body = json, .body_len = strlen(json)};
    bs_core_on_http_response(core, 4242, &res);
    bs_http_response_clear(&res);
    CHECK_INT(grid_count(core), 0);
    test_env_free(env);
}

/* A timeout while the request was out keeps the last good catalog. */
static void test_a_failed_answer_keeps_the_last_good_catalog(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/movies/m.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_TIMEOUT);
    env->http.hold = true;
    bs_core *core = start_and_sync(env);
    CHECK_INT(fake_http_held_to(&env->http, FAKE_RADARR_MOVIES_URL), 1);
    fake_http_release(&env->http);
    CHECK_INT(grid_count(core), 1);
    CHECK_STR(grid_title(core, "tmdb:603"), "The Matrix");
    test_env_free(env);
}

/* A Radarr v6 /movie entry, trimmed to the fields bigscreen reads plus a
 * few it doesn't. */
static const char realistic_movie[] =
    "[{\"title\":\"Amélie\",\"originalTitle\":\"Le Fabuleux Destin d'Amélie Poulain\","
    "\"alternateTitles\":[{\"sourceType\":\"tmdb\",\"title\":\"Amelie from Montmartre\"},"
    "{\"sourceType\":\"tmdb\",\"title\":\"Die fabelhafte Welt der Amélie\"}],"
    "\"sortTitle\":\"amelie\",\"sizeOnDisk\":123,\"status\":\"released\","
    "\"overview\":\"A shy waitress decides to change the lives of those around her.\","
    "\"images\":[{\"coverType\":\"poster\",\"url\":\"/MediaCover/7/poster.jpg?lastWrite=638431234\","
    "\"remoteUrl\":\"https://image.tmdb.org/p.jpg\"},"
    "{\"coverType\":\"fanart\",\"url\":\"/MediaCover/7/fanart.jpg?lastWrite=638431999\"}],"
    "\"year\":2001,\"hasFile\":true,\"monitored\":false,\"runtime\":122,"
    "\"imdbId\":\"tt0211915\",\"tmdbId\":194,\"certification\":\"R\","
    "\"genres\":[\"Comedy\",\"Romance\"],"
    "\"ratings\":{\"imdb\":{\"votes\":800000,\"value\":8.3,\"type\":\"user\"},"
    "\"tmdb\":{\"votes\":10000,\"value\":7.9,\"type\":\"user\"}},"
    "\"movieFile\":{\"id\":70,\"movieId\":7,\"relativePath\":\"Amelie.mkv\","
    "\"path\":\"/data/movies/Amelie (2001)/Amelie.mkv\",\"size\":8123456789,"
    "\"dateAdded\":\"2025-03-04T05:06:07.1234567Z\",\"mediaInfo\":{\"audioLanguages\":\"French\"}},"
    "\"id\":7}]";

/* What the sync extracted, as the Movie page shows it. (Sort title and
 * Library membership show in the grid's order and contents, tested in
 * test_movies_grid.c; the file's dateAdded in Arrival, below.) */
static void test_light_sync_extracts_what_the_movie_page_shows_and_keeps_raw_json(void)
{
    test_env *env = test_env_new();
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200, realistic_movie);
    bs_core *core = start_and_sync(env);
    const char *k = "tmdb:194";
    CHECK_STR(grid_title(core, k), "Amélie");
    const bs_model_info *info = first_movie_page(core);
    CHECK_STR(info->subject.key, k);
    CHECK_STR(info->title, "Amélie");
    CHECK_INT(info->year, 2001);
    CHECK_STR(info->overview, "A shy waitress decides to change the lives of those around her.");
    CHECK_INT(info->runtime_min, 122);
    CHECK(info->rating > 8.29 && info->rating < 8.31); /* IMDb before TMDB */
    CHECK_STR(info->certification, "R");
    CHECK_STR(info->images[BS_IMAGE_POSTER], "radarr:7:poster:638431234");
    CHECK_STR(info->images[BS_IMAGE_FANART], "radarr:7:fanart:638431999");
    CHECK(info->images[BS_IMAGE_CLEARLOGO] == NULL);
    CHECK_INT(arrival_of(env, k), ms("2025-03-04T05:06:07.123Z"));
    char *raw = catalog_raw_json(env, k);
    CHECK_CONTAINS(raw, "\"audioLanguages\":\"French\"");
    CHECK_CONTAINS(raw, "\"originalTitle\":\"Le Fabuleux Destin d'Amélie Poulain\"");
    free(raw);
    test_env_free(env);
}

static void test_rating_falls_back_to_tmdb(void)
{
    test_env *env = test_env_new();
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200,
                      "[{\"id\":1,\"tmdbId\":5,\"title\":\"Four Rooms\",\"hasFile\":true,"
                      "\"movieFile\":{\"path\":\"/m/f.mkv\",\"dateAdded\":\"2026-01-01T00:00:00Z\"},"
                      "\"ratings\":{\"tmdb\":{\"value\":6.1}}}]");
    bs_core *core = start_and_sync(env);
    const bs_model_info *info = first_movie_page(core);
    CHECK(info->rating > 6.09 && info->rating < 6.11);
    test_env_free(env);
}

static void test_a_movie_without_tmdb_id_is_keyed_by_imdb_id(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.imdb = "tt0000001", .title = "Obscure", .file = "/m/o.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.title = "No Ids At All", .file = "/m/n.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = start_and_sync(env);
    CHECK_STR(grid_title(core, "imdb:tt0000001"), "Obscure");
    CHECK_INT(arrival_of(env, "imdb:tt0000001"), ms("2026-01-01T00:00:00Z"));
    CHECK_INT(grid_count(core), 1); /* nothing could be remembered about the other */
    test_env_free(env);
}

static void test_a_failed_sync_keeps_the_last_good_catalog(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    CHECK_INT(grid_count(start_and_sync(env)), 1);

    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 500, "oops");
    CHECK_INT(grid_count(start_and_sync(env)), 1);
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 401, "{\"error\":\"Unauthorized\"}");
    CHECK_INT(grid_count(start_and_sync(env)), 1);
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_TIMEOUT);
    CHECK_INT(grid_count(start_and_sync(env)), 1);
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200, "[{\"id\":1,\"tmdbId\":1,");
    CHECK_INT(grid_count(start_and_sync(env)), 1);
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200, "{\"not\":\"a list\"}");
    CHECK_INT(grid_count(start_and_sync(env)), 1);
    test_env_free(env);
}

static void test_removed_movies_leave_the_catalog_but_keep_their_arrival(void)
{
    test_env *env = test_env_new();
    fake_movie both[] = {
        {.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 2, .title = "Aliens", .file = "/m/b.mkv", .date_added = "2026-02-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, both, 2);
    CHECK_INT(grid_count(start_and_sync(env)), 2);

    fake_radarr_serve_movies(&env->http, both, 1);
    bs_core *core = start_and_sync(env);
    CHECK_INT(grid_count(core), 1);
    CHECK(grid_item(core, "tmdb:2") == NULL);
    CHECK(catalog_raw_json(env, "tmdb:2") == NULL);
    CHECK_INT(arrival_of(env, "tmdb:2"), ms("2026-02-01T00:00:00Z"));

    /* Re-added later with a new Radarr id: still the same Movie. */
    fake_clock_advance(&env->clock, 86400000);
    fake_movie readded[] = {both[0], {.id = 99, .tmdb = 2, .title = "Aliens", .file = "/m/b.mkv",
                                      .date_added = "2026-02-01T00:00:00Z"}};
    fake_radarr_serve_movies(&env->http, readded, 2);
    CHECK_INT(grid_count(start_and_sync(env)), 2);
    CHECK_INT(arrival_of(env, "tmdb:2"), ms("2026-02-01T00:00:00Z"));
    test_env_free(env);
}

/* ---- Arrival ---------------------------------------------------------------- */

static void test_arrival_is_seeded_from_date_added_on_first_sight(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2024-05-06T07:08:09Z"},
        {.tmdb = 2, .title = "Aliens", .file = "/m/b.mkv", .date_added = "2024-05-06T09:08:09+02:00"},
        {.tmdb = 3, .title = "Alien 3"},
    };
    fake_radarr_serve_movies(&env->http, movies, 3);
    start_and_sync(env);
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2024-05-06T07:08:09Z"));
    CHECK_INT(arrival_of(env, "tmdb:2"), ms("2024-05-06T07:08:09Z"));
    CHECK_INT(arrival_of(env, "tmdb:3"), -1); /* known, but not arrived */
    test_env_free(env);
}

static void test_a_file_with_no_date_arrives_now(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "garbage"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    CHECK_INT(arrival_of(env, "tmdb:1"), env->clock.wall_ms);
    test_env_free(env);
}

/* bigscreen saw the Movie without a file, then was off for a while; Radarr
 * reports a dateAdded from before that last sighting. Arrival must not
 * predate a moment bigscreen knew there was no file. */
static void test_arrival_after_downtime_is_clamped_to_the_last_sighting_without_a_file(void)
{
    test_env *env = test_env_new();
    fake_movie wanted[] = {{.tmdb = 1, .title = "Alien"}};
    fake_radarr_serve_movies(&env->http, wanted, 1);
    start_and_sync(env);
    int64_t last_seen_without = env->clock.wall_ms; /* 2026-11-09T00:00:00Z */
    test_env_stop(env);

    fake_clock_advance(&env->clock, 3 * 86400000LL);
    fake_movie arrived[] = {{.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-11-01T00:00:00Z"}};
    fake_radarr_serve_movies(&env->http, arrived, 1);
    start_and_sync(env);
    CHECK_INT(arrival_of(env, "tmdb:1"), last_seen_without);
    test_env_free(env);
}

static void test_arrival_after_downtime_uses_a_later_date_added(void)
{
    test_env *env = test_env_new();
    fake_movie wanted[] = {{.tmdb = 1, .title = "Alien"}};
    fake_radarr_serve_movies(&env->http, wanted, 1);
    start_and_sync(env);
    test_env_stop(env);

    fake_clock_advance(&env->clock, 3 * 86400000LL);
    fake_movie arrived[] = {{.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-11-10T12:00:00Z"}};
    fake_radarr_serve_movies(&env->http, arrived, 1);
    start_and_sync(env);
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2026-11-10T12:00:00Z"));
    test_env_free(env);
}

static void test_an_upgrade_never_changes_arrival(void)
{
    test_env *env = test_env_new();
    fake_movie first[] = {{.tmdb = 1, .title = "Alien", .file = "/m/Alien.720p.mkv",
                           .date_added = "2026-01-01T00:00:00Z", .size = 100}};
    fake_radarr_serve_movies(&env->http, first, 1);
    start_and_sync(env);

    fake_clock_advance(&env->clock, 86400000);
    fake_movie upgraded[] = {{.tmdb = 1, .title = "Alien", .file = "/m/Alien.2160p.mkv",
                              .date_added = "2026-11-09T06:00:00Z", .size = 900}};
    fake_radarr_serve_movies(&env->http, upgraded, 1);
    start_and_sync(env);
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2026-01-01T00:00:00Z"));
    char *raw = catalog_raw_json(env, "tmdb:1");
    CHECK_CONTAINS(raw, "/m/Alien.2160p.mkv"); /* the new file is what Play will use (ticket 09) */
    free(raw);
    test_env_free(env);
}

/* A file deleted and later replaced is a new Arrival (no file -> file). */
static void test_a_file_that_comes_back_arrives_again(void)
{
    test_env *env = test_env_new();
    fake_movie with_file[] = {{.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"}};
    fake_movie without[] = {{.tmdb = 1, .title = "Alien"}};
    fake_radarr_serve_movies(&env->http, with_file, 1);
    start_and_sync(env);

    fake_clock_advance(&env->clock, 86400000);
    fake_radarr_serve_movies(&env->http, without, 1);
    start_and_sync(env);
    int64_t gone_at = env->clock.wall_ms;
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2026-01-01T00:00:00Z"));

    fake_clock_advance(&env->clock, 86400000);
    fake_radarr_serve_movies(&env->http, with_file, 1); /* same old dateAdded */
    start_and_sync(env);
    CHECK_INT(arrival_of(env, "tmdb:1"), gone_at);
    test_env_free(env);
}

static void test_arrival_survives_losing_the_catalog(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    test_env_stop(env);
    char *catalog = bs_dirs_catalog_db(&env->dirs);
    remove(catalog);
    free(catalog);

    fake_clock_advance(&env->clock, 86400000);
    CHECK_INT(grid_count(start_and_sync(env)), 1);
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2026-01-01T00:00:00Z"));
    test_env_free(env);
}

/* A Movie with a file, seen again unchanged, is not written again: a read
 * only connection sees state.db's data_version stay put. */
static int64_t data_version(sqlite3 *db)
{
    sqlite3_stmt *st;
    int64_t out = -1;
    if (sqlite3_prepare_v2(db, "PRAGMA data_version", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    return out;
}

static void test_an_unchanged_radarr_sync_does_not_write_state_db(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 2, .title = "Aliens", .file = "/m/b.mkv", .date_added = "2026-01-02T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    start_and_sync(env);
    test_env_stop(env);
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *watcher = NULL;
    CHECK(sqlite3_open_v2(path, &watcher, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK);
    free(path);
    int64_t before = data_version(watcher);
    fake_clock_advance(&env->clock, 3600000);
    start_and_sync(env);
    CHECK_INT(fake_http_calls_to(&env->http, "http://radarr.test"), 2);
    CHECK_INT(data_version(watcher), before);
    sqlite3_close(watcher);
    test_env_free(env);
}

/* D-sync step 9: Radarr's light sync skips a reply both stores hold the
 * mark of. A commit that reached catalog.db only leaves state.db's mark
 * behind, so the same reply is committed in full and Arrival comes back. */
static void test_an_unchanged_reply_after_a_half_commit_is_committed_in_full(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2026-01-01T00:00:00Z"));
    test_env_stop(env);
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    CHECK(sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK);
    CHECK(sqlite3_exec(db, "DELETE FROM movie_arrival; DELETE FROM store_info WHERE key = 'sync_mark_radarr'", NULL,
                       NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    free(path);
    CHECK_INT(arrival_of(env, "tmdb:1"), NO_ROW);
    fake_clock_advance(&env->clock, 3600000); /* within a day: a light sync */
    start_and_sync(env);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2026-01-01T00:00:00Z"));
    test_env_free(env);
}

/* Whether Home's row `title` holds `key`. */
static bool home_row_has(bs_core *core, const char *title, const char *key)
{
    const bs_screen_model *m = bs_core_model(core);
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].title && strcmp(m->sections[i].title, title) == 0)
            for (size_t k = 0; k < m->sections[i].item_count; k++)
                if (strcmp(m->sections[i].items[k].subject.key, key) == 0)
                    return true;
    return false;
}

/* The repair writes Arrival only (the catalog rows are the same), and
 * Home, shown from the catalog before it, gets the card (Codex R2D3,
 * ticket 202). */
static void test_a_repaired_arrival_reloads_home(void)
{
    int section = test_start_section;
    test_start_section = -1; /* Home stays shown */
    test_env *env = test_env_new();
    fake_movie movies[] = {{.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-11-08T00:00:00Z"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = start_and_sync(env);
    CHECK(home_row_has(core, "Recently Added Movies", "tmdb:1"));
    test_env_stop(env);
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    CHECK(sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK);
    CHECK(sqlite3_exec(db, "DELETE FROM movie_arrival; DELETE FROM store_info WHERE key = 'sync_mark_radarr'", NULL,
                       NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    free(path);
    core = test_env_start(env);
    CHECK(!home_row_has(core, "Recently Added Movies", "tmdb:1")); /* shown before the sync */
    bs_core_tick(core);
    CHECK_INT(arrival_of(env, "tmdb:1"), ms("2026-11-08T00:00:00Z"));
    CHECK(home_row_has(core, "Recently Added Movies", "tmdb:1"));
    test_env_free(env);
    test_start_section = section;
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_light_sync_fetches_every_movie_in_one_call);
    RUN(test_light_sync_commits_when_the_answer_arrives);
    RUN(test_an_unexpected_answer_is_ignored);
    RUN(test_a_failed_answer_keeps_the_last_good_catalog);
    RUN(test_light_sync_extracts_what_the_movie_page_shows_and_keeps_raw_json);
    RUN(test_rating_falls_back_to_tmdb);
    RUN(test_a_movie_without_tmdb_id_is_keyed_by_imdb_id);
    RUN(test_a_failed_sync_keeps_the_last_good_catalog);
    RUN(test_removed_movies_leave_the_catalog_but_keep_their_arrival);
    RUN(test_arrival_is_seeded_from_date_added_on_first_sight);
    RUN(test_a_file_with_no_date_arrives_now);
    RUN(test_arrival_after_downtime_is_clamped_to_the_last_sighting_without_a_file);
    RUN(test_arrival_after_downtime_uses_a_later_date_added);
    RUN(test_an_upgrade_never_changes_arrival);
    RUN(test_a_file_that_comes_back_arrives_again);
    RUN(test_arrival_survives_losing_the_catalog);
    RUN(test_an_unchanged_radarr_sync_does_not_write_state_db);
    RUN(test_an_unchanged_reply_after_a_half_commit_is_committed_in_full);
    RUN(test_a_repaired_arrival_reloads_home);
    return test_report();
}
