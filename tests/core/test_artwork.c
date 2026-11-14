/* The core's half of the Artwork Pipeline: after a Catalog Sync it asks the
 * Artwork port for each Library Title's art (through mediacover, with the
 * key), stands a title card in for a missing poster, asks for a backdrop
 * fallback when there's no fanart, and forgets the art of removed Titles
 * and replaced images. The handles it asks for are the ones in the Screen
 * Model. */
#include <sqlite3.h>
#include <stdlib.h>

#include "../test.h"
#include "core/artwork.h"
#include "core/core_internal.h"
#include "harness.h"

#define MC "http://radarr.test:7878/api/v3/mediacover/"

static bs_core *start_and_sync(test_env *env)
{
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static const bs_model_item *grid_item(bs_core *core, size_t i)
{
    const bs_model_section *g = bs_model_find_section(bs_core_model(core), BS_SECTION_GRID);
    return g && i < g->item_count ? &g->items[i] : NULL;
}

static void dump_calls(const fake_artwork *a)
{
    for (size_t i = 0; i < a->calls.count; i++)
        fprintf(stderr, "  artwork: %s\n", (const char *)a->calls.items[i]);
}

#define CHECK_CALL(env, call)                                                              \
    do {                                                                                   \
        bool has_ = fake_artwork_has(&(env)->artwork, (call));                             \
        CHECK_AT(has_, __FILE__, __LINE__, "no artwork call \"%s\"", (call));              \
        if (!has_)                                                                         \
            dump_calls(&(env)->artwork);                                                   \
    } while (0)

static void test_a_sync_asks_for_each_movies_art_through_mediacover(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/m/m.mkv", .date_added = "2026-01-01T00:00:00Z",
         .poster = "111", .fanart = "222", .clearlogo = "333"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = start_and_sync(env);
    CHECK_INT(env->artwork.calls.count, 3);
    CHECK_CALL(env, "request poster radarr:7:poster:111 " MC "7/poster.jpg key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    CHECK_CALL(env, "request fanart radarr:7:fanart:222 " MC "7/fanart.jpg key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    CHECK_CALL(env, "request clearlogo radarr:7:clearlogo:333 " MC "7/clearlogo.png key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    /* The handles asked for are the Screen Model's. */
    const bs_model_item *item = grid_item(core, 0);
    CHECK(item != NULL);
    if (item) {
        CHECK_STR(item->images[BS_IMAGE_POSTER], "radarr:7:poster:111");
        CHECK_STR(item->images[BS_IMAGE_FANART], "radarr:7:fanart:222");
        CHECK_STR(item->images[BS_IMAGE_CLEARLOGO], "radarr:7:clearlogo:333");
    }
    test_env_free(env);
}

/* Posters come first (A–Z), then fanart, then clearlogos: the grid needs
 * posters soonest. */
static void test_posters_are_asked_for_first(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 1, .tmdb = 1, .title = "Bravo", .file = "/m/b.mkv", .fanart = "f", .clearlogo = "c"},
        {.id = 2, .tmdb = 2, .title = "Alpha", .file = "/m/a.mkv", .fanart = "f"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    start_and_sync(env);
    const char *expected[] = {"request poster radarr:2:", "request poster radarr:1:", "request fanart radarr:2:",
                              "request fanart radarr:1:", "request clearlogo radarr:1:"};
    CHECK_INT(env->artwork.calls.count, 5);
    for (size_t i = 0; i < 5 && i < env->artwork.calls.count; i++)
        CHECK_AT(strncmp(env->artwork.calls.items[i], expected[i], strlen(expected[i])) == 0, __FILE__, __LINE__,
                 "call %zu is \"%s\", expected \"%s...\"", i, (const char *)env->artwork.calls.items[i], expected[i]);
    test_env_free(env);
}

static void test_no_fanart_asks_for_a_backdrop_from_the_poster(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/m/m.mkv", .poster = "111"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = start_and_sync(env);
    CHECK_INT(env->artwork.calls.count, 1);
    CHECK_CALL(env, "request poster radarr:7:poster:111 " MC "7/poster.jpg key=0f9e8d7c6b5a49382716f5e4d3c2b1a0 backdrop");
    const bs_model_item *item = grid_item(core, 0);
    CHECK(item && item->images[BS_IMAGE_FANART] == NULL && item->images[BS_IMAGE_CLEARLOGO] == NULL);
    test_env_free(env);
}

/* No poster: a generated title card stands in, and the Screen Model
 * carries its handle as the poster. */
static void test_no_poster_asks_for_a_title_card(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/m/m.mkv", .no_poster = true, .fanart = "2"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = start_and_sync(env);
    CHECK_INT(fake_artwork_count(&env->artwork, "request title title:tmdb:603:"), 1);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster"), 0);
    const bs_model_item *item = grid_item(core, 0);
    CHECK(item != NULL);
    if (item && item->images[BS_IMAGE_POSTER]) {
        char *call = bs_xasprintf("request title %s \"The Matrix\" 1999", item->images[BS_IMAGE_POSTER]);
        CHECK_CALL(env, call);
        free(call);
    } else {
        CHECK_AT(0, __FILE__, __LINE__, "expected a title card handle as the poster");
    }
    test_env_free(env);
}

/* A title card for a renamed Movie is a new image. */
static void test_a_new_title_makes_a_new_title_card(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.id = 7, .tmdb = 603, .title = "Matrix", .year = 1999, .file = "/m/m.mkv", .no_poster = true}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = start_and_sync(env);
    char *old = bs_xstrdup(grid_item(core, 0)->images[BS_IMAGE_POSTER]);
    movies[0].title = "The Matrix";
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_artwork_reset(&env->artwork);
    core = start_and_sync(env);
    const char *now = grid_item(core, 0)->images[BS_IMAGE_POSTER];
    CHECK(now && strcmp(now, old) != 0);
    char *forget = bs_xasprintf("forget %s", old);
    CHECK_CALL(env, forget);
    free(forget);
    free(old);
    test_env_free(env);
}

/* Only Library Titles (with a file) get art. */
static void test_movies_without_a_file_get_no_art(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.id = 7, .tmdb = 603, .title = "The Matrix", .year = 1999, .fanart = "2"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    CHECK_INT(env->artwork.calls.count, 0);
    test_env_free(env);
}

/* A changed token is a new handle: the new image is asked for and the old
 * one forgotten. Unchanged images are asked for again (the adapter skips
 * what it has, and retries what failed). */
static void test_a_changed_token_refetches_and_forgets_the_old_image(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "111", .fanart = "222"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    movies[0].poster = "999";
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_artwork_reset(&env->artwork);
    start_and_sync(env); /* a restart runs the startup sync again */
    CHECK_CALL(env, "forget radarr:7:poster:111");
    CHECK_CALL(env, "request poster radarr:7:poster:999 " MC "7/poster.jpg key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    CHECK_CALL(env, "request fanart radarr:7:fanart:222 " MC "7/fanart.jpg key=0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 1);
    test_env_free(env);
}

static void test_a_removed_movie_has_its_art_forgotten(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "1", .fanart = "2", .clearlogo = "3"},
        {.id = 8, .tmdb = 949, .title = "Heat", .file = "/m/h.mkv", .poster = "4"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    start_and_sync(env);
    fake_radarr_serve_movies(&env->http, movies + 1, 1);
    fake_artwork_reset(&env->artwork);
    start_and_sync(env);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 3);
    CHECK_CALL(env, "forget radarr:7:poster:1");
    CHECK_CALL(env, "forget radarr:7:fanart:2");
    CHECK_CALL(env, "forget radarr:7:clearlogo:3");
    CHECK_INT(fake_artwork_count(&env->artwork, "request"), 1);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster radarr:8:poster:4"), 1);
    test_env_free(env);
}

/* Wayfinder 08: art is deleted only when its Title is removed or the image
 * replaced. A Movie that loses its file keeps its art (and isn't asked for
 * while it has none), so a file coming back costs no re-download. */
static void test_a_movie_that_loses_its_file_keeps_its_art(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "1", .fanart = "2"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    movies[0].file = NULL;
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_artwork_reset(&env->artwork);
    start_and_sync(env);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 0);
    CHECK_INT(fake_artwork_count(&env->artwork, "request"), 0);
    test_env_free(env);
}

/* A failed sync changes nothing, so nothing is asked for or forgotten. */
static void test_a_failed_sync_neither_asks_nor_forgets(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env);
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    fake_artwork_reset(&env->artwork);
    start_and_sync(env);
    CHECK_INT(env->artwork.calls.count, 0);
    test_env_free(env);
}

/* Art is asked for only once the sync's answer is committed. */
static void test_art_waits_for_the_sync_answer(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    env->http.hold = true;
    start_and_sync(env);
    CHECK_INT(env->artwork.calls.count, 0);
    fake_http_release(&env->http);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster radarr:7:"), 1);
    test_env_free(env);
}

/* Without an Artwork port (the CLI-only paths) a sync still works. */
static void test_no_artwork_port_is_fine(void)
{
    test_env *env = test_env_new();
    env->ports.artwork = NULL;
    fake_movie movies[] = {{.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = start_and_sync(env);
    CHECK(grid_item(core, 0) != NULL);
    test_env_free(env);
}

/* D-sync step 9: art is asked for when a sync changed something, or at the
 * first good sync of a run (which repairs art whose download failed in an
 * earlier run). */
#define RADARR_HISTORY "http://radarr.test:7878/api/v3/history/since*"
#define IMPORTED "[{\"eventType\":\"downloadFolderImported\",\"date\":\"2026-11-09T00:05:00Z\"}]"

static void test_an_unchanged_sync_asks_for_no_art(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "1", .fanart = "2"},
        {.id = 8, .tmdb = 949, .title = "Heat", .file = "/m/h.mkv", .poster = "4"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = start_and_sync(env);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster"), 2);
    fake_artwork_reset(&env->artwork);
    /* The quick check finds news: a light sync of the same Movies. */
    fake_http_respond(&env->http, RADARR_HISTORY, 200, IMPORTED);
    fake_clock_advance(&env->clock, 15 * 60000);
    bs_core_tick(core);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(fake_artwork_count(&env->artwork, "request"), 0);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 0);
    test_env_free(env);
}

static void test_the_first_sync_of_a_run_asks_for_all_art_even_when_nothing_changed(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "1", .fanart = "2"},
        {.id = 8, .tmdb = 949, .title = "Heat", .file = "/m/h.mkv", .poster = "4"},
        {.id = 9, .tmdb = 100, .title = "Wanted"}, /* no file: not in the Library */
    };
    fake_radarr_serve_movies(&env->http, movies, 3);
    start_and_sync(env);
    fake_artwork_reset(&env->artwork);
    start_and_sync(env); /* a restart: the same Movies */
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster"), 2);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster radarr:7:poster:1 "), 1);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster radarr:8:poster:4 "), 1);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 0);
    test_env_free(env);
}

/* PL-8: once both sources' first good sync is in, the art cache is told
 * to keep only the catalog's handles (Titles without a file too), once a
 * run. */
static bool kept(const test_env *env, const char *handle)
{
    for (size_t i = 0; i < env->artwork.kept.count; i++)
        if (strcmp(env->artwork.kept.items[i], handle) == 0)
            return true;
    return false;
}

static void test_the_art_cache_keeps_only_the_catalog_once_both_sources_synced(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "1", .fanart = "2"},
        {.id = 9, .tmdb = 100, .title = "Wanted", .poster = "5"}, /* no file: in the catalog, not the Library */
    };
    fake_series series[] = {{.id = 3, .tvdb = 81189, .title = "Breaking Bad", .poster = "p", .clearlogo = "c"}};
    fake_radarr_serve_movies(&env->http, movies, 2);
    fake_sonarr_serve(&env->http, series, 1);
    bs_core *core = start_and_sync(env);
    CHECK_INT(env->artwork.keep_calls, 1);
    CHECK_INT(env->artwork.kept.count, 5);
    CHECK(kept(env, "radarr:7:poster:1"));
    CHECK(kept(env, "radarr:7:fanart:2"));
    CHECK(kept(env, "radarr:9:poster:5"));
    CHECK(kept(env, "sonarr:3:poster:p"));
    CHECK(kept(env, "sonarr:3:clearlogo:c"));
    /* A later sync that changes something: no second sweep this run. */
    fake_http_respond(&env->http, RADARR_HISTORY, 200, IMPORTED);
    movies[0].fanart = "3";
    fake_radarr_serve_movies(&env->http, movies, 2);
    fake_clock_advance(&env->clock, 15 * 60000);
    bs_core_tick(core);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget radarr:7:fanart:2"), 1);
    CHECK_INT(env->artwork.keep_calls, 1);
    test_env_free(env);
}

/* A source that failed has not had its good sync: no sweep, which would
 * take its Titles' art, until it has. */
static void test_no_sweep_while_a_source_fails(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "1"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    start_and_sync(env); /* catalog.db has the Movie */
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    env->artwork.keep_calls = 0;
    bs_core *core = start_and_sync(env); /* a restart with Radarr down; Sonarr fine */
    CHECK_INT(env->artwork.keep_calls, 0);
    fake_radarr_serve_movies(&env->http, movies, 1); /* back: the retry is a light sync */
    for (int i = 0; i < 8 && !env->artwork.keep_calls; i++) {
        fake_clock_advance(&env->clock, 15 * 60000);
        bs_core_tick(core);
    }
    CHECK_INT(env->artwork.keep_calls, 1);
    CHECK(kept(env, "radarr:7:poster:1"));
    test_env_free(env);
}

/* An empty catalog names no handle: nothing is swept. */
static void test_an_empty_catalog_sweeps_nothing(void)
{
    test_env *env = test_env_new();
    fake_radarr_serve_movies(&env->http, NULL, 0);
    start_and_sync(env);
    CHECK_INT(env->artwork.keep_calls, 0);
    test_env_free(env);
}

/* A catalog that can't be listed whole (here Series' table is gone under
 * it) is never the keep list: the Movies' handles alone would sweep every
 * Series' art. */
static void test_a_catalog_that_cant_be_listed_whole_sweeps_nothing(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.id = 7, .tmdb = 603, .title = "The Matrix", .file = "/m/m.mkv", .poster = "1"}};
    fake_series series[] = {{.id = 3, .tvdb = 81189, .title = "Breaking Bad", .poster = "p"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_sonarr_serve(&env->http, series, 1);
    bs_core *core = start_and_sync(env);
    CHECK_INT(env->artwork.keep_calls, 1);
    sqlite3 *db = bs_core_library_db(core);
    bs_ptr_list all;
    CHECK(bs_artwork_catalog_handles(db, &all));
    CHECK_INT((int)all.count, 2);
    bs_ptr_list_clear(&all, free);
    CHECK(sqlite3_exec(db, "ALTER TABLE series RENAME TO series_gone", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(!bs_artwork_catalog_handles(db, &all));
    CHECK_INT((int)all.count, 1); /* what could be read */
    bs_ptr_list_clear(&all, free);
    bs_artwork_keep_catalog(db, &env->artwork.port);
    CHECK_INT(env->artwork.keep_calls, 1);
    CHECK(sqlite3_exec(db, "ALTER TABLE series_gone RENAME TO series", NULL, NULL, NULL) == SQLITE_OK);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_a_sync_asks_for_each_movies_art_through_mediacover);
    RUN(test_posters_are_asked_for_first);
    RUN(test_no_fanart_asks_for_a_backdrop_from_the_poster);
    RUN(test_no_poster_asks_for_a_title_card);
    RUN(test_a_new_title_makes_a_new_title_card);
    RUN(test_movies_without_a_file_get_no_art);
    RUN(test_a_changed_token_refetches_and_forgets_the_old_image);
    RUN(test_a_removed_movie_has_its_art_forgotten);
    RUN(test_a_movie_that_loses_its_file_keeps_its_art);
    RUN(test_a_failed_sync_neither_asks_nor_forgets);
    RUN(test_art_waits_for_the_sync_answer);
    RUN(test_no_artwork_port_is_fine);
    RUN(test_an_unchanged_sync_asks_for_no_art);
    RUN(test_the_first_sync_of_a_run_asks_for_all_art_even_when_nothing_changed);
    RUN(test_the_art_cache_keeps_only_the_catalog_once_both_sources_synced);
    RUN(test_no_sweep_while_a_source_fails);
    RUN(test_an_empty_catalog_sweeps_nothing);
    RUN(test_a_catalog_that_cant_be_listed_whole_sweeps_nothing);
    return test_report();
}
