/*
 * Notices (ticket 20): raising by key, the 8 s toast, clearing, Dismiss,
 * holding the toast during playback, the rail's "N notices" entry and the
 * Notices page, "Can't reach Radarr. Showing your library as of ..." and the
 * background startup checks that raise them. Fake Catalog Source answers,
 * share files, Actions and clock advances in; the Screen Model out.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/notices.h"
#include "core/tunables.h"
#include "harness.h"
#include "harness_os.h"

#define SONARR "http://sonarr.test:8989/api/v3"
#define RADARR "http://radarr.test:7878/api/v3"
#define HOUR_MS 3600000LL

/* ---- The module itself: raise, toast timing, clear, dismiss --------------- */

static void test_a_raised_notice_toasts_for_8_seconds_then_stays_listed(void)
{
    bs_notices *n = bs_notices_new();
    bs_notices_raise(n, "a", "Something is wrong.");
    CHECK(bs_notices_toast(n) == NULL); /* shown by the next sync */
    bs_notices_sync(n, 1000, false);
    CHECK_STR(bs_notices_toast(n), "Something is wrong.");
    CHECK_INT(bs_notices_next_deadline_ms(n), 1000 + BS_NOTICE_TOAST_MS);
    bs_notices_sync(n, 1000 + BS_NOTICE_TOAST_MS - 1, false);
    CHECK_STR(bs_notices_toast(n), "Something is wrong.");
    bs_notices_sync(n, 1000 + BS_NOTICE_TOAST_MS, false);
    CHECK(bs_notices_toast(n) == NULL);
    CHECK_INT(bs_notices_next_deadline_ms(n), -1);
    CHECK_INT(bs_notices_count(n), 1);
    bs_notices_free(n);
}

static void test_raising_the_same_notice_again_does_not_toast_again(void)
{
    bs_notices *n = bs_notices_new();
    bs_notices_raise(n, "a", "One.");
    bs_notices_sync(n, 0, false);
    bs_notices_sync(n, BS_NOTICE_TOAST_MS, false);
    CHECK(!bs_notices_raise(n, "a", "One."));
    bs_notices_sync(n, BS_NOTICE_TOAST_MS + 1, false);
    CHECK(bs_notices_toast(n) == NULL);
    CHECK_INT(bs_notices_count(n), 1);
    bs_notices_free(n);
}

static void test_toasts_come_one_at_a_time(void)
{
    bs_notices *n = bs_notices_new();
    bs_notices_raise(n, "a", "First.");
    bs_notices_raise(n, "b", "Second.");
    bs_notices_sync(n, 0, false);
    CHECK_STR(bs_notices_toast(n), "First.");
    bs_notices_sync(n, BS_NOTICE_TOAST_MS, false);
    CHECK_STR(bs_notices_toast(n), "Second.");
    bs_notices_sync(n, 2 * BS_NOTICE_TOAST_MS, false);
    CHECK(bs_notices_toast(n) == NULL);
    CHECK_INT(bs_notices_count(n), 2);
    bs_notices_free(n);
}

static void test_a_notice_clears_itself_and_takes_its_toast_with_it(void)
{
    bs_notices *n = bs_notices_new();
    bs_notices_raise(n, "a", "One.");
    bs_notices_sync(n, 0, false);
    CHECK(bs_notices_clear(n, "a"));
    CHECK(bs_notices_toast(n) == NULL);
    CHECK_INT(bs_notices_count(n), 0);
    CHECK(!bs_notices_clear(n, "a"));
    bs_notices_free(n);
}

static void test_dismiss_hides_it_until_its_cause_changes(void)
{
    bs_notices *n = bs_notices_new();
    bs_notices_raise(n, "a", "One.");
    bs_notices_sync(n, 0, false);
    bs_notices_dismiss(n, "a");
    CHECK_INT(bs_notices_count(n), 0);
    CHECK(bs_notices_toast(n) == NULL);
    /* The same cause, raised again: still hidden. */
    CHECK(!bs_notices_raise(n, "a", "One."));
    CHECK_INT(bs_notices_count(n), 0);
    /* The cause changed (a different sentence): back, with a toast. */
    CHECK(bs_notices_raise(n, "a", "One, differently."));
    CHECK_INT(bs_notices_count(n), 1);
    bs_notices_sync(n, 5, false);
    CHECK_STR(bs_notices_toast(n), "One, differently.");
    /* Cleared and raised again: a new Notice. */
    bs_notices_dismiss(n, "a");
    bs_notices_clear(n, "a");
    bs_notices_raise(n, "a", "One, differently.");
    CHECK_INT(bs_notices_count(n), 1);
    bs_notices_free(n);
}

static void test_the_toast_is_held_while_a_session_runs_and_shown_in_full_after(void)
{
    bs_notices *n = bs_notices_new();
    bs_notices_raise(n, "a", "Raised during playback.");
    bs_notices_sync(n, 100, true);
    CHECK(bs_notices_toast(n) == NULL);
    CHECK_INT(bs_notices_next_deadline_ms(n), -1);
    bs_notices_sync(n, 100 + 60 * 60 * 1000, true); /* an hour of film */
    CHECK(bs_notices_toast(n) == NULL);
    bs_notices_sync(n, 5000000, false);
    CHECK_STR(bs_notices_toast(n), "Raised during playback.");
    CHECK_INT(bs_notices_next_deadline_ms(n), 5000000 + BS_NOTICE_TOAST_MS);
    /* A session starting under a showing toast hides it; it returns whole. */
    bs_notices_sync(n, 5002000, true);
    CHECK(bs_notices_toast(n) == NULL);
    bs_notices_sync(n, 6000000, false);
    CHECK_INT(bs_notices_next_deadline_ms(n), 6000000 + BS_NOTICE_TOAST_MS);
    bs_notices_free(n);
}

/* ---- Through the core ------------------------------------------------------- */

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

static void advance(test_env *env, int64_t ms)
{
    fake_clock_advance(&env->clock, ms);
    int64_t due = bs_core_next_deadline_ms(env->core);
    if (due >= 0 && env->clock.monotonic_ms >= due)
        bs_core_tick(env->core);
}

static bool has_notice_containing(bs_core *core, const char *text)
{
    const bs_model_notices *n = &model(core)->notices;
    for (size_t i = 0; i < n->count; i++)
        if (strstr(n->items[i].sentence, text))
            return true;
    return false;
}

/* Config with a rule per source, into a stand-in share holding a movie. */
static void load_config(test_env *env, const char *extra_rules)
{
    const char *tv = test_env_mkdir(env, "share/TV");
    const char *movies = test_env_mkdir(env, "share/Movies");
    char *toml = bs_xasprintf("%s"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\nsource = \"sonarr\"\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\nsource = \"radarr\"\n%s",
                              test_minimal_config, tv, movies, extra_rules ? extra_rules : "");
    const bs_config_result *r = test_env_load_config(env, toml);
    CHECK(r->config != NULL);
    free(toml);
}

static void serve_movies(test_env *env)
{
    test_env_write(env, "share/Movies/Dune (2021)/Dune.mkv", "not really a video", 0644);
    test_env_write(env, "share/Movies/Alien/Alien.mkv", "not really a video", 0644);
    fake_movie movies[] = {
        {.tmdb = 438631, .title = "Dune", .year = 2021, .file = "/movies/Dune (2021)/Dune.mkv",
         .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 348, .title = "Alien", .year = 1979, .file = "/movies/Alien/Alien.mkv",
         .date_added = "2026-01-02T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
}

/* The share file of Sonarr's one Episode (the fake's default path). */
#define BLUEY "share/TV/Bluey/S01E01.mkv"

static void serve_healthy_sources(test_env *env)
{
    fake_http *h = &env->http;
    fake_http_respond(h, SONARR "/system/status", 200, "{\"appName\":\"Sonarr\",\"version\":\"4.0.20.1\"}");
    fake_http_respond(h, RADARR "/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6.4.4.1\"}");
    fake_http_respond(h, SONARR "/rootfolder", 200, "[{\"id\":1,\"path\":\"/tv/\",\"accessible\":true}]");
    fake_http_respond(h, RADARR "/rootfolder", 200, "[{\"id\":1,\"path\":\"/movies\",\"accessible\":true}]");
    /* Sonarr's sample file comes from the catalog its sync stores. */
    static const fake_episode bluey_episodes[] = {{1, 1, 5001, "The Magic Xylophone", "2018-10-01T00:00:00Z", 1, NULL, 0}};
    static const fake_series series[] = {
        {.id = 9, .tvdb = 300, .title = "Bluey", .year = 2018, .episodes = bluey_episodes, .episode_count = 1}};
    fake_sonarr_serve(h, series, 1);
    test_env_write(env, BLUEY, "not really a video", 0644);
    serve_movies(env);
}

static void remove_share_file(test_env *env, const char *relpath)
{
    char *path = bs_path_join(BS_PATH_POSIX, env->root, relpath);
    remove(path);
    free(path);
}

/* A catalog from a good sync, then a fresh core (a restart) for the test. */
static void seed_catalog_then_restart(test_env *env)
{
    serve_movies(env);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(bs_model_find_section(model(core), BS_SECTION_GRID)->item_count == 2);
    test_env_stop(env);
}

static void test_an_unreachable_radarr_keeps_the_library_with_one_notice_giving_its_age(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    fake_clock_advance(&env->clock, 2 * HOUR_MS);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);

    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK_INT(bs_model_find_section(model(core), BS_SECTION_GRID)->item_count, 2); /* the last catalog */
    CHECK_INT(model(core)->notices.count, 1);
    CHECK_CONTAINS(model(core)->notices.items[0].sentence, "Can't reach Radarr. Showing your library as of 2 hours ago.");
    CHECK_CONTAINS(model(core)->notices.items[0].sentence, "connection refused"); /* the reason */
    CHECK_STR(model(core)->notices.toast, model(core)->notices.items[0].sentence);
    CHECK_STR(model(core)->notices.label, "1 notice");
    test_env_free(env);
}

/* Sonarr's light sync raises and clears its own Notice, as Radarr's does. */
static void test_an_unreachable_sonarr_raises_its_notice_and_a_good_sync_clears_it(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, SONARR "/series", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(has_notice_containing(core, "Can't reach Sonarr"));
    test_env_stop(env);
    fake_http_respond(&env->http, SONARR "/series", 200, "[]");
    core = test_env_start(env);
    bs_core_tick(core);
    CHECK(!has_notice_containing(core, "Sonarr"));
    test_env_free(env);
}

static void test_the_toast_ends_after_8_seconds_but_the_notice_stays(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_TIMEOUT);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    int64_t next_check = env->clock.monotonic_ms + 15 * 60000; /* the quick check (ticket 17) */
    CHECK(model(core)->notices.toast != NULL);
    CHECK_INT(model(core)->next_deadline_ms, env->clock.monotonic_ms + BS_NOTICE_TOAST_MS);

    advance(env, BS_NOTICE_TOAST_MS - 1);
    CHECK(model(core)->notices.toast != NULL);
    advance(env, 1);
    CHECK(model(core)->notices.toast == NULL);
    CHECK_INT(model(core)->notices.count, 1);
    CHECK_INT(model(core)->next_deadline_ms, next_check);
    test_env_free(env);
}

static void test_a_good_sync_clears_the_notice(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    /* Radarr's status check fails but its sync works: the problem was
     * transient, and the good sync clears the one Notice for the source. */
    fake_http_fail(&env->http, RADARR "/system/status", BS_HTTP_CONNECT_FAILED);
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 0);
    fake_http_release(&env->http);
    CHECK_INT(model(core)->notices.count, 0); /* raised by the status answer, cleared by the sync's */
    test_env_free(env);
}

static void test_only_the_first_failure_raises_the_notice(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    fake_http_fail(&env->http, RADARR "/system/status", BS_HTTP_CONNECT_FAILED);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    /* The status check and the sync both failed: one Notice for Radarr. */
    CHECK_INT(model(core)->notices.count, 1);
    advance(env, BS_NOTICE_TOAST_MS);
    CHECK(model(core)->notices.toast == NULL);
    test_env_free(env);
}

static void test_the_rail_has_a_notices_entry_that_opens_the_notices_page(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);

    for (int i = 0; i < BS_POSTER_GRID_COLUMNS; i++)
        press(core, BS_ACTION_LEFT);
    CHECK(model(core)->rail.focused);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_DOWN); /* never wraps; the last entry is the notices */
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_ENTRY_COUNT);
    CHECK_STR(model(core)->notices.label, "1 notice");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    const bs_model_section *list = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK(list != NULL);
    CHECK_INT(list->item_count, 1);
    CHECK_CONTAINS(list->items[0].lines[0], "Can't reach Radarr.");
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

static void test_the_rail_has_no_notices_entry_without_notices(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    serve_movies(env);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(model(core)->notices.label == NULL);
    for (int i = 0; i < BS_POSTER_GRID_COLUMNS; i++)
        press(core, BS_ACTION_LEFT);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_DOWN);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_ENTRY_COUNT - 1);
    test_env_free(env);
}

static void test_dismiss_from_the_menu_hides_the_notice_and_its_rail_entry(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    for (int i = 0; i < BS_POSTER_GRID_COLUMNS; i++)
        press(core, BS_ACTION_LEFT);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);

    press(core, BS_ACTION_MENU);
    CHECK(model(core)->overlay.active);
    const bs_model_item *entry = bs_model_overlay_focused(model(core));
    CHECK(entry != NULL);
    CHECK_STR(entry->lines[0], "Dismiss");
    press(core, BS_ACTION_SELECT);

    CHECK(!model(core)->overlay.active);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    CHECK_INT(model(core)->notices.count, 0);
    CHECK(model(core)->notices.label == NULL);
    const bs_model_section *list = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK_INT(list->item_count, 0);
    CHECK_STR(list->empty_text, "No notices");
    test_env_free(env);
}

/* Batch 12 step 3: a Dismiss is BS_CHANGE_NOTICES, which only the Notices
 * page reloads for (not the grid under it, nor parked Home). */
static void test_dismissing_a_notice_reloads_only_the_notices_page(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    for (int i = 0; i < BS_POSTER_GRID_COLUMNS; i++)
        press(core, BS_ACTION_LEFT);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    press(core, BS_ACTION_MENU);
    CHECK(model(core)->overlay.active);
    uint64_t reloads = bs_core_reload_count(core);
    press(core, BS_ACTION_SELECT); /* Dismiss */
    CHECK_INT(model(core)->notices.count, 0);
    CHECK_INT(bs_core_reload_count(core) - reloads, 1);
    test_env_free(env);
}

/* CS-10: a Notice that clears itself tells the Notices page, which clamps
 * its focus then, not at the next press. Focus is on the second of two; the
 * second clears; a third arrives: focus is still on the first. */
static void test_a_notice_that_clears_itself_reaches_the_notices_page(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    serve_movies(env);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    bs_core_notice_raise(core, "test-a", "First.");
    bs_core_notice_raise(core, "test-b", "Second.");
    for (int i = 0; i < BS_POSTER_GRID_COLUMNS; i++)
        press(core, BS_ACTION_LEFT);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    press(core, BS_ACTION_DOWN);
    CHECK_STR(bs_model_focused(model(core))->lines[0], "Second.");
    bs_core_notice_clear(core, "test-b");
    bs_core_notice_raise(core, "test-c", "Third.");
    const bs_model_section *list = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK_INT(list->item_count, 2);
    CHECK_STR(bs_model_focused(model(core))->lines[0], "First.");
    test_env_free(env);
}

/* ---- Holding during playback ----------------------------------------------- */

static void test_a_notice_raised_during_playback_toasts_after_it(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core); /* the sync is asked, not answered yet */

    press(core, BS_ACTION_SELECT); /* the first Movie's page */
    press(core, BS_ACTION_SELECT); /* Play */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    /* The first frame (a load that never gets there gives up at 60 s, ticket 21). */
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});

    fake_http_release(&env->http); /* the sync fails, mid-playback */
    CHECK_INT(model(core)->notices.count, 1);
    CHECK(model(core)->notices.toast == NULL);
    advance(env, 10 * BS_NOTICE_TOAST_MS);
    CHECK(model(core)->notices.toast == NULL);

    press(core, BS_ACTION_BACK); /* "Stop watching?" */
    ANSWER_STOP(core);           /* stop: back on the page */
    /* The loop's next tick: Sonarr's sync, answered during the film,
     * commits now (sync_runner.c). */
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK(model(core)->notices.toast != NULL);
    CHECK_INT(model(core)->next_deadline_ms, env->clock.monotonic_ms + BS_NOTICE_TOAST_MS);
    advance(env, BS_NOTICE_TOAST_MS);
    CHECK(model(core)->notices.toast == NULL);
    CHECK_INT(model(core)->notices.count, 1);
    test_env_free(env);
}

static void test_a_toast_showing_when_playback_starts_waits_for_the_end(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(model(core)->notices.toast != NULL);

    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_SELECT); /* Play */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK(model(core)->notices.toast == NULL);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->notices.toast != NULL);
    test_env_free(env);
}

/* ---- The background startup checks ------------------------------------------ */

static void test_checks_wait_for_the_first_tick_and_find_nothing_wrong_when_all_is_well(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    serve_healthy_sources(env);
    seed_catalog_then_restart(env); /* not a first launch, which ticks to get the library */
    env->run_background_checks = true;
    size_t seeded = env->http.call_count;
    bs_core *core = test_env_start(env);
    CHECK_INT(env->http.call_count, seeded); /* the first screen first */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    bs_core_tick(core);
    CHECK(env->http.call_count > seeded);
    CHECK_INT(model(core)->notices.count, 0);
    /* One sample file per root folder was opened through the async probe. */
    CHECK_INT(env->fs.probe_count, 2);
    /* Sonarr's came from the catalog: no /episodefile, and the only /series
     * is the sync's. */
    size_t series_calls = 0;
    for (size_t i = seeded; i < env->http.call_count; i++) {
        CHECK(strstr(env->http.calls[i].url, "/episodefile") == NULL);
        series_calls += strcmp(env->http.calls[i].url, SONARR "/series") == 0;
    }
    CHECK_INT(series_calls, 1);
    test_env_free(env);
}

/* Sonarr's sample file is picked once its first good sync of the run is
 * stored. */
static void test_sonarrs_sample_waits_for_its_first_good_sync(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    serve_healthy_sources(env);
    seed_catalog_then_restart(env);
    env->run_background_checks = true;
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    /* Everything answers but Sonarr's /series. */
    while (fake_http_release_one(&env->http, RADARR) || fake_http_release_one(&env->http, SONARR "/system") ||
           fake_http_release_one(&env->http, SONARR "/rootfolder"))
        ;
    CHECK_INT(fake_http_held_to(&env->http, SONARR "/series"), 1);
    CHECK_INT(env->fs.probe_count, 1); /* Radarr's */
    env->http.hold = false;
    fake_http_release(&env->http);
    CHECK_INT(env->fs.probe_count, 2);
    CHECK_INT(model(core)->notices.count, 0);
    test_env_free(env);
}

static void test_a_sonarr_that_never_syncs_has_no_sample_checked(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    fake_http_respond(&env->http, SONARR "/series", 500, "oops");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    CHECK(bs_core_notice_sentence(core, "source:sonarr") != NULL);
    CHECK_INT(env->fs.probe_count, 1); /* Radarr's only */
    test_env_free(env);
}

static void test_a_missing_sonarr_sample_names_the_file_from_the_catalog(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    remove_share_file(env, BLUEY);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    char *bluey = bs_path_join(BS_PATH_POSIX, env->root, BLUEY);
    char *expected = bs_xasprintf("This file isn't on the Media Share. Check the path mapping or Sonarr. %s", bluey);
    CHECK_STR(model(core)->notices.items[0].sentence, expected);
    free(expected);
    free(bluey);
    test_env_free(env);
}

static void test_checks_that_are_not_asked_for_do_not_run(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    serve_healthy_sources(env);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(env->fs.probe_count, 0);
    for (size_t i = 0; i < env->http.call_count; i++)
        CHECK(strstr(env->http.calls[i].url, "system/status") == NULL);
    test_env_free(env);
}

static void test_an_unreachable_source_at_startup_raises_a_notice_with_the_reason(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    /* Sonarr down altogether: the status check and the light sync both find
     * it, and they share the one "source:sonarr" Notice (a good sync clears
     * it, so a refused status with a working /series isn't a real case). */
    fake_http_fail(&env->http, SONARR "/*", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    CHECK_CONTAINS(model(core)->notices.items[0].sentence, "Can't reach Sonarr at http://sonarr.test:8989");
    CHECK_CONTAINS(model(core)->notices.items[0].sentence, "Check sonarr.url");
    test_env_free(env);
}

static void test_the_wrong_app_at_a_url_raises_a_notice(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    fake_http_respond(&env->http, SONARR "/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6.4.4.1\"}");
    fake_http_respond(&env->http, SONARR "/series", 404, ""); /* Radarr has no /series */
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(has_notice_containing(core, "sonarr.url http://sonarr.test:8989 points at Radarr, not Sonarr. Fix sonarr.url."));
    test_env_free(env);
}

static void test_a_root_folder_without_a_rule_raises_a_notice(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    fake_http_respond(&env->http, RADARR "/rootfolder", 200,
                      "[{\"id\":1,\"path\":\"/movies\",\"accessible\":true},{\"id\":2,\"path\":\"/kids\",\"accessible\":true}]");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    CHECK_STR(model(core)->notices.items[0].sentence,
              "Radarr root folder /kids has no path mapping. Run bigscreen paths on this machine.");
    test_env_free(env);
}

static void test_a_sample_file_missing_from_the_share_raises_a_notice(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    remove_share_file(env, "share/Movies/Alien/Alien.mkv");
    remove_share_file(env, "share/Movies/Dune (2021)/Dune.mkv");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    CHECK_CONTAINS(model(core)->notices.items[0].sentence,
                   "This file isn't on the Media Share. Check the path mapping or Radarr. ");
    CHECK_CONTAINS(model(core)->notices.items[0].sentence, "/share/Movies/");
    test_env_free(env);
}

static void test_an_unreadable_sample_file_raises_the_permission_notice(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    char *bluey = bs_path_join(BS_PATH_POSIX, env->root, BLUEY);
    fake_fs_fail(&env->fs, bluey, EACCES);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    char *expected = bs_xasprintf("bigscreen isn't allowed to read this file. Check its permissions on the NAS. %s", bluey);
    CHECK_STR(model(core)->notices.items[0].sentence, expected);
    free(expected);
    free(bluey);
    test_env_free(env);
}

/* A sample file the Media Share can't read while the share itself answers:
 * the sentence names the file. */
static void test_a_sample_that_cannot_be_read_names_the_file(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    char *bluey = bs_path_join(BS_PATH_POSIX, env->root, BLUEY);
    fake_fs_fail(&env->fs, bluey, EIO);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    char *expected = bs_xasprintf("The Media Share couldn't read this file. %s", bluey);
    CHECK_STR(model(core)->notices.items[0].sentence, expected);
    free(expected);
    free(bluey);
    test_env_free(env);
}

static void test_a_media_share_that_cannot_be_reached_raises_the_unavailable_notice(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    char *movies = bs_path_join(BS_PATH_POSIX, env->root, "share/Movies");
    fake_fs_fail(&env->fs, movies, EIO);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    char *expected = bs_xasprintf("The Media Share isn't available at %s.", movies);
    CHECK_STR(model(core)->notices.items[0].sentence, expected);
    free(expected);
    free(movies);
    test_env_free(env);
}

/* The server can't be reached: the probe says the share is down with the
 * file's answer, and nothing more is asked of the share. */
static void test_a_failed_sample_on_a_dead_share_raises_media_share_without_a_second_call(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    char *movies = bs_path_join(BS_PATH_POSIX, env->root, "share/Movies");
    fake_fs_fail(&env->fs, movies, EHOSTUNREACH);
    fake_fs_share(&env->fs, movies);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    char *expected = bs_xasprintf("The Media Share isn't available at %s.", movies);
    CHECK_STR(model(core)->notices.items[0].sentence, expected);
    CHECK_INT(env->fs.classify_followups, 0);
    CHECK_INT(env->fs.share_sync_calls, 0);
    free(expected);
    free(movies);
    test_env_free(env);
}

/* An unmounted share that left its mount point as an empty folder: the
 * sample file is "missing", but that is the share, as for Play's start
 * check (wayfinder 18), not a file to fix. */
static void test_a_missing_sample_on_an_empty_mount_point_is_the_share(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    char *movies = bs_path_join(BS_PATH_POSIX, env->root, "share/Movies");
    char *dune = bs_path_join(BS_PATH_POSIX, movies, "Dune (2021)");
    char *alien = bs_path_join(BS_PATH_POSIX, movies, "Alien");
    harness_os_remove_tree(dune);
    harness_os_remove_tree(alien);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(model(core)->notices.count, 1);
    char *expected = bs_xasprintf("The Media Share isn't available at %s.", movies);
    CHECK_STR(model(core)->notices.items[0].sentence, expected);
    free(expected);
    free(alien);
    free(dune);
    free(movies);
    test_env_free(env);
}

static void test_the_sample_probe_is_asynchronous(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    remove_share_file(env, "share/Movies/Alien/Alien.mkv");
    remove_share_file(env, "share/Movies/Dune (2021)/Dune.mkv");
    env->fs.hold = true; /* the Media Share is slow to answer */
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(env->fs.probe_count, 2);
    CHECK_INT(model(core)->notices.count, 0);   /* still waiting; the window isn't */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    fake_fs_release(&env->fs);
    CHECK_INT(model(core)->notices.count, 1);
    test_env_free(env);
}

/* A Windows host whose Media Share is \\Vault\Public: the start-up check
 * runs with both sources' samples there, and `error` on the Movies share.
 * Returns the media-share Notice's sentence (the env's; NULL: none). */
static const char *unc_share_notice(test_env *env, int error)
{
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    char *toml = bs_xasprintf("%s"
                              "[[path_map]]\nfrom = \"/tv\"\nto = '\\\\Vault\\Public\\TV'\nsource = \"sonarr\"\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = '\\\\Vault\\Public\\Movies'\nsource = \"radarr\"\n",
                              test_minimal_config);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    env->run_background_checks = true;
    serve_healthy_sources(env);
    test_env_write(env, "drives/UNC/Vault/Public/TV/Bluey/S01E01.mkv", "not really a video", 0644);
    test_env_write(env, "drives/UNC/Vault/Public/Movies/Dune (2021)/Dune.mkv", "not really a video", 0644);
    test_env_write(env, "drives/UNC/Vault/Public/Movies/Alien/Alien.mkv", "not really a video", 0644);
    fake_fs_fail(&env->fs, "//Vault/Public/Movies", error);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(env->fs.probe_count, 2);
    CHECK_INT(model(core)->notices.count, 1);
    return bs_core_notice_sentence(core, "media-share");
}

/* Windows couldn't sign in to the share's server: the Notice says what to
 * do, in --check's words (batch 16 answer 5). */
static void test_a_sign_in_failure_on_the_share_says_how_to_fix_it(void)
{
    test_env *env = test_env_new();
    CHECK_STR(unc_share_notice(env, BS_FS_ESIGNIN),
              "The Media Share isn't available at \\\\Vault\\Public\\Movies. Check the credentials Windows has saved "
              "for Vault (Credential Manager).");
    test_env_free(env);
}

static void test_a_share_server_that_does_not_answer_says_so(void)
{
    test_env *env = test_env_new();
    CHECK_STR(unc_share_notice(env, EHOSTUNREACH),
              "The Media Share isn't available at \\\\Vault\\Public\\Movies. Check that Vault is on and on the network.");
    test_env_free(env);
}

/* An HTTP port with no asynchronous `start` (as `bigscreen --check`'s):
 * the app makes no checks, raises nothing and doesn't crash. */
static void test_the_checks_end_quietly_without_an_asynchronous_http_port(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    serve_healthy_sources(env);
    seed_catalog_then_restart(env);
    env->run_background_checks = true;
    env->http.port.start = NULL;
    size_t seeded = env->http.call_count;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(env->http.call_count, seeded);
    CHECK_INT(env->fs.probe_count, 0);
    CHECK_INT(model(core)->notices.count, 0);
    test_env_free(env);
}

/* Coverage pass (2026-11-12), Windows ticket 36: the keys overlay opens
 * over the Notices page too, and Esc closes it without leaving the page. */
static void test_the_keys_overlay_opens_over_the_notices_page(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    seed_catalog_then_restart(env);
    fake_http_fail(&env->http, RADARR "/movie", BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    for (int i = 0; i < BS_POSTER_GRID_COLUMNS; i++)
        press(core, BS_ACTION_LEFT);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    bs_core_on_key(core, &(bs_raw_key){"F1", 59, true, NULL, false});
    bs_core_on_key(core, &(bs_raw_key){"F1", 59, false, NULL, false});
    CHECK(model(core)->help.active);
    bs_core_on_key(core, &(bs_raw_key){"Escape", 1, true, NULL, false});
    bs_core_on_key(core, &(bs_raw_key){"Escape", 1, false, NULL, false});
    CHECK(!model(core)->help.active);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_a_raised_notice_toasts_for_8_seconds_then_stays_listed);
    RUN(test_raising_the_same_notice_again_does_not_toast_again);
    RUN(test_toasts_come_one_at_a_time);
    RUN(test_a_notice_clears_itself_and_takes_its_toast_with_it);
    RUN(test_dismiss_hides_it_until_its_cause_changes);
    RUN(test_the_toast_is_held_while_a_session_runs_and_shown_in_full_after);
    RUN(test_an_unreachable_radarr_keeps_the_library_with_one_notice_giving_its_age);
    RUN(test_an_unreachable_sonarr_raises_its_notice_and_a_good_sync_clears_it);
    RUN(test_the_toast_ends_after_8_seconds_but_the_notice_stays);
    RUN(test_a_good_sync_clears_the_notice);
    RUN(test_only_the_first_failure_raises_the_notice);
    RUN(test_the_rail_has_a_notices_entry_that_opens_the_notices_page);
    RUN(test_the_keys_overlay_opens_over_the_notices_page);
    RUN(test_the_rail_has_no_notices_entry_without_notices);
    RUN(test_dismiss_from_the_menu_hides_the_notice_and_its_rail_entry);
    RUN(test_dismissing_a_notice_reloads_only_the_notices_page);
    RUN(test_a_notice_that_clears_itself_reaches_the_notices_page);
    RUN(test_a_notice_raised_during_playback_toasts_after_it);
    RUN(test_a_toast_showing_when_playback_starts_waits_for_the_end);
    RUN(test_checks_wait_for_the_first_tick_and_find_nothing_wrong_when_all_is_well);
    RUN(test_sonarrs_sample_waits_for_its_first_good_sync);
    RUN(test_a_sonarr_that_never_syncs_has_no_sample_checked);
    RUN(test_a_missing_sonarr_sample_names_the_file_from_the_catalog);
    RUN(test_checks_that_are_not_asked_for_do_not_run);
    RUN(test_an_unreachable_source_at_startup_raises_a_notice_with_the_reason);
    RUN(test_the_wrong_app_at_a_url_raises_a_notice);
    RUN(test_a_root_folder_without_a_rule_raises_a_notice);
    RUN(test_a_sample_file_missing_from_the_share_raises_a_notice);
    RUN(test_an_unreadable_sample_file_raises_the_permission_notice);
    RUN(test_a_sample_that_cannot_be_read_names_the_file);
    RUN(test_a_media_share_that_cannot_be_reached_raises_the_unavailable_notice);
    RUN(test_a_failed_sample_on_a_dead_share_raises_media_share_without_a_second_call);
    RUN(test_a_missing_sample_on_an_empty_mount_point_is_the_share);
    RUN(test_the_sample_probe_is_asynchronous);
    RUN(test_a_sign_in_failure_on_the_share_says_how_to_fix_it);
    RUN(test_a_share_server_that_does_not_answer_says_so);
    RUN(test_the_checks_end_quietly_without_an_asynchronous_http_port);
    return test_report();
}
