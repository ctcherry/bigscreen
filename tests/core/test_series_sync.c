/* Catalog Sync for Sonarr: the light sync's requests (/series, then
 * /episode only for Series whose statistics changed), the Series grid it
 * fills (Library membership), keeping the last good catalog through
 * failures, Episode Arrival and keys in state.db (including the fallback
 * key's carry-over), and Series art. Actions and fake HTTP answers in; the
 * Screen Model, the requests made and state.db out. */
#include "series_helpers.h"

#include "core/core_internal.h"
#include "core/store/catalog.h"
#include "core/timefmt.h"

static int64_t ms(const char *iso)
{
    int64_t out = 0;
    bs_parse_iso8601_ms(iso, &out);
    return out;
}

static const fake_episode two_files[] = {
    {1, 1, 1001, "Pilot", "2025-01-10T02:00:00Z", 11, "2026-02-01T00:00:00Z", 0},
    {1, 2, 1002, "Second", "2025-01-17T02:00:00Z", 12, "2026-02-02T00:00:00Z", 0},
};
static const fake_episode no_files[] = {
    {1, 1, 3001, "Announced", "2027-01-10T02:00:00Z", 0, NULL, 0},
};
static const fake_episode one_file[] = {
    {1, 1, 2001, "Only", "2025-03-01T02:00:00Z", 21, NULL, 0},
};

static void test_light_sync_fetches_the_series_list_then_episodes_per_series(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .year = 2025, .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .year = 2024, .episodes = one_file, .episode_count = 1},
    };
    bs_core *core = start_with_series(env, series, 2);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_SERIES_URL), 1);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_EPISODES_URL), 2);
    char *u1 = fake_sonarr_episodes_url(1), *u2 = fake_sonarr_episodes_url(2);
    CHECK_INT(fake_http_calls_to(&env->http, u1), 1);
    CHECK_INT(fake_http_calls_to(&env->http, u2), 1);
    free(u1);
    free(u2);
    for (size_t i = 0; i < env->http.call_count; i++)
        if (strncmp(env->http.calls[i].url, FAKE_SONARR_URL, strlen(FAKE_SONARR_URL)) == 0)
            CHECK_STR(env->http.calls[i].api_key, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
    open_series_grid(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_grid);
    CHECK_LABELS(grid(core), "Alpha Station | North of Night");
    CHECK_STR(grid_item(core, "tvdb:100")->lines[1], "2025");
    CHECK_INT(grid_item(core, "tvdb:100")->subject.kind, BS_SUBJECT_SERIES);
    test_env_free(env);
}

static void test_the_grid_shows_only_series_with_an_episode_file(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 300, .title = "Nothing Yet", .episodes = no_files, .episode_count = 1},
        {.tvdb = 400, .title = "No Episodes At All"},
    };
    bs_core *core = start_with_series(env, series, 3);
    open_series_grid(core);
    CHECK_LABELS(grid(core), "North of Night");
    test_env_free(env);
}

static void test_an_empty_library_says_no_series_yet(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, NULL, 0);
    open_series_grid(core);
    CHECK_INT(grid(core)->item_count, 0);
    CHECK_STR(grid(core)->empty_text, "No Series yet");
    CHECK_INT(grid(core)->columns, 7);
    test_env_free(env);
}

/* Episodes are fetched again only for Series whose statistics moved. */
static void test_a_later_sync_refetches_only_series_whose_statistics_changed(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    start_with_series(env, series, 2);
    restart(env);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_EPISODES_URL), 2); /* none new */

    series[1].stats = "upgraded";
    fake_sonarr_serve(&env->http, series, 2);
    restart(env);
    char *u2 = fake_sonarr_episodes_url(2);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_EPISODES_URL), 3);
    CHECK_INT(fake_http_calls_to(&env->http, u2), 2);
    free(u2);
    test_env_free(env);
}

/* Nothing is committed until every Episode answer is in, and the window
 * keeps working meanwhile. */
static void test_the_sync_commits_once_every_episode_answer_is_in(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    fake_sonarr_serve(&env->http, series, 2);
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(fake_http_release_one(&env->http, FAKE_SONARR_SERIES_URL));
    CHECK_INT(fake_http_held_to(&env->http, FAKE_SONARR_EPISODES_URL), 2);
    CHECK(fake_http_release_one(&env->http, FAKE_SONARR_EPISODES_URL));
    fake_http_release_one(&env->http, FAKE_RADARR_MOVIES_URL); /* no Movies (404) */
    /* Nothing is committed yet: with no Movies, the first launch stays on
     * "Getting your library…" until Sonarr's Episodes are in (ticket 17). */
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    /* Another tick while the sync is out doesn't start a second one. */
    fake_clock_advance(&env->clock, 1000);
    bs_core_tick(core);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_SERIES_URL), 1);
    CHECK(fake_http_release_one(&env->http, FAKE_SONARR_EPISODES_URL));
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    open_series_grid(core);
    CHECK(grid(core) != NULL);
    if (grid(core))
        CHECK_LABELS(grid(core), "Alpha Station | North of Night");
    test_env_free(env);
}

static void test_a_failed_series_list_keeps_the_last_good_catalog(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2}};
    start_with_series(env, series, 1);
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_TIMEOUT);
    bs_core *core = restart(env);
    open_series_grid(core);
    CHECK_LABELS(grid(core), "North of Night");
    fake_http_respond(&env->http, FAKE_SONARR_SERIES_URL, 200, "{not json");
    core = restart(env);
    open_series_grid(core);
    CHECK_LABELS(grid(core), "North of Night");
    test_env_free(env);
}

/* One Series' failed Episode fetch is logged; that Series keeps its old
 * Episodes, the rest of the sync goes through, and the next sync asks
 * again. */
static void test_a_failed_episode_fetch_keeps_that_series_old_episodes(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    start_with_series(env, series, 2);
    /* North of Night loses its files in Sonarr, but the fetch fails;
     * Alpha Station is renamed. */
    series[0].episodes = no_files;
    series[0].episode_count = 1;
    series[1].title = "Alpha Station Redux";
    fake_sonarr_serve(&env->http, series, 2);
    char *u1 = fake_sonarr_episodes_url(1);
    fake_http_fail(&env->http, u1, BS_HTTP_TIMEOUT);
    bs_core *core = restart(env);
    open_series_grid(core);
    CHECK_LABELS(grid(core), "Alpha Station Redux | North of Night");
    CHECK(open_series(core, "tvdb:100"));
    CHECK(row(core, "S1·E2") != NULL);
    /* Next time it is fetched again, and now applied. */
    fake_sonarr_serve(&env->http, series, 2);
    core = restart(env);
    CHECK_INT(fake_http_calls_to(&env->http, u1), 3);
    open_series_grid(core);
    CHECK_LABELS(grid(core), "Alpha Station Redux");
    free(u1);
    test_env_free(env);
}

static void test_a_failed_episode_fetch_on_the_first_sync_leaves_that_series_out(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    fake_sonarr_serve(&env->http, series, 2);
    char *u2 = fake_sonarr_episodes_url(2);
    fake_http_respond(&env->http, u2, 500, "oops");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    open_series_grid(core);
    CHECK_LABELS(grid(core), "North of Night");
    free(u2);
    test_env_free(env);
}

static void test_a_removed_series_leaves_the_grid_but_keeps_its_watch_state(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    bs_core *core = start_with_series(env, series, 2);
    CHECK(open_series(core, "tvdb:200"));
    CHECK(mark_row(core, "Season 1", "S1·E1"));
    fake_sonarr_serve(&env->http, series, 1);
    core = restart(env);
    open_series_grid(core);
    CHECK_LABELS(grid(core), "North of Night");
    CHECK_INT(watched_of(env, "tvdb:200:ep:2001"), 1);
    /* Re-added: it comes back Watched. */
    fake_sonarr_serve(&env->http, series, 2);
    core = restart(env);
    CHECK(open_series(core, "tvdb:200"));
    CHECK(row(core, "S1·E1") && row(core, "S1·E1")->watched);
    test_env_free(env);
}

/* ---- Episode Arrival and keys ---------------------------------------------------- */

static void test_episode_arrival_is_seeded_from_the_files_date_added(void)
{
    test_env *env = test_env_new();
    fake_episode eps[] = {
        {1, 1, 1001, "Pilot", "2025-01-10T02:00:00Z", 11, "2026-02-01T10:00:00Z", 0},
        {1, 2, 1002, "Second", "2025-01-17T02:00:00Z", 0, NULL, 0},
    };
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = eps, .episode_count = 2}};
    start_with_series(env, series, 1);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1001"), ms("2026-02-01T10:00:00Z"));
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1002"), -1); /* seen, no file yet */
    /* Its file arrives during downtime with an older dateAdded: clamped to
     * the last sighting without a file. */
    int64_t last_seen = env->clock.wall_ms;
    fake_clock_advance(&env->clock, 86400000);
    eps[1].file = 12;
    eps[1].date_added = "2026-01-01T00:00:00Z";
    fake_sonarr_serve(&env->http, series, 1);
    restart(env);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1002"), last_seen);
    /* An upgrade (a new file) never changes it. */
    eps[1].file = 13;
    eps[1].date_added = "2026-12-01T00:00:00Z";
    fake_sonarr_serve(&env->http, series, 1);
    restart(env);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1002"), last_seen);
    test_env_free(env);
}

/* An Episode without a tvdbId is keyed by Season and episode number. When
 * Sonarr later learns its tvdbId, what state.db holds under the old key
 * moves to the new one in the same sync. */
static void test_an_episode_key_falls_back_and_carries_over_when_a_tvdb_id_arrives(void)
{
    test_env *env = test_env_new();
    fake_episode eps[] = {
        {1, 1, 0, "Pilot", "2025-01-10T02:00:00Z", 11, "2026-02-01T00:00:00Z", 0},
        {1, 2, 0, "Second", "2025-01-17T02:00:00Z", 12, "2026-02-02T00:00:00Z", 0},
    };
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = eps, .episode_count = 2}};
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(mark_row(core, "Season 1", "S1·E1"));
    CHECK_INT(watched_of(env, "tvdb:100:s01e01"), 1);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:s01e01"), ms("2026-02-01T00:00:00Z"));

    eps[0].tvdb = 1001;
    series[0].stats = "tvdb ids";
    fake_sonarr_serve(&env->http, series, 1);
    core = restart(env);
    CHECK_INT(watched_of(env, "tvdb:100:ep:1001"), 1);
    CHECK_INT(watched_of(env, "tvdb:100:s01e01"), NO_ROW);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1001"), ms("2026-02-01T00:00:00Z"));
    CHECK_INT(episode_arrival_of(env, "tvdb:100:s01e01"), NO_ROW);
    CHECK(open_series(core, "tvdb:100"));
    const bs_model_item *r = row(core, "S1·E1");
    CHECK(r && r->watched);
    CHECK(r && r->subject.kind == BS_SUBJECT_EPISODE && strcmp(r->subject.key, "tvdb:100:ep:1001") == 0);
    CHECK_STR(main_label(core), "Play S1·E2");
    test_env_free(env);
}

/* Codex KD-02: when the tvdb key already has a row of its own, the two
 * rows merge as the carry-over moves the old one: Watched wins (with when
 * it first became Watched), the more recently played row gives the Resume
 * Point and last played time, and no row is left on the old key. */
static void test_a_carry_over_onto_an_existing_row_merges_the_two(void)
{
    test_env *env = test_env_new();
    fake_episode eps[] = {
        {1, 1, 0, "Pilot", "2025-01-10T02:00:00Z", 11, "2026-02-01T00:00:00Z", 0},
        {1, 2, 0, "Second", "2025-01-17T02:00:00Z", 12, "2026-02-02T00:00:00Z", 0},
    };
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = eps, .episode_count = 2}};
    start_with_series(env, series, 1);
    /* key, watched, resume_ms, duration_ms, last_played_ms, watched_at_ms */
    restart_with_state(env,
                       "INSERT INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms, watched_at_ms)"
                       " VALUES ('tvdb:100:s01e01', 1, NULL, 2700000, 5000, 5000),"
                       " ('tvdb:100:ep:1001', 0, 300000, 2700000, 1000, NULL),"
                       " ('tvdb:100:s01e02', 0, 600000, NULL, 9000, NULL),"
                       " ('tvdb:100:ep:1002', 1, NULL, 2700000, 2000, 2000)",
                       NULL);
    bs_core_tick(env->core);
    eps[0].tvdb = 1001;
    eps[1].tvdb = 1002;
    series[0].stats = "tvdb ids";
    fake_sonarr_serve(&env->http, series, 1);
    restart(env);
    const char *sql[] = {"SELECT watched FROM watch_state WHERE key = ?1",
                         "SELECT resume_ms FROM watch_state WHERE key = ?1",
                         "SELECT duration_ms FROM watch_state WHERE key = ?1",
                         "SELECT last_played_ms FROM watch_state WHERE key = ?1",
                         "SELECT watched_at_ms FROM watch_state WHERE key = ?1"};
    /* The old row was the newer one, and Watched. */
    CHECK_INT(state_int(env, sql[0], "tvdb:100:ep:1001"), 1);
    CHECK_INT(state_int(env, sql[1], "tvdb:100:ep:1001"), -1);
    CHECK_INT(state_int(env, sql[2], "tvdb:100:ep:1001"), 2700000);
    CHECK_INT(state_int(env, sql[3], "tvdb:100:ep:1001"), 5000);
    CHECK_INT(state_int(env, sql[4], "tvdb:100:ep:1001"), 5000);
    /* The old row was the newer one, a rewatch in progress; the new one
     * Watched. */
    CHECK_INT(state_int(env, sql[0], "tvdb:100:ep:1002"), 1);
    CHECK_INT(state_int(env, sql[1], "tvdb:100:ep:1002"), 600000);
    CHECK_INT(state_int(env, sql[2], "tvdb:100:ep:1002"), 2700000);
    CHECK_INT(state_int(env, sql[3], "tvdb:100:ep:1002"), 9000);
    CHECK_INT(state_int(env, sql[4], "tvdb:100:ep:1002"), 2000);
    CHECK_INT(watched_of(env, "tvdb:100:s01e01"), NO_ROW);
    CHECK_INT(watched_of(env, "tvdb:100:s01e02"), NO_ROW);
    test_env_free(env);
}

/* Codex R3C-1: a Menu open on an Episode during the sync that gives it a
 * tvdbId acts on the key the Episode has now. Mark watched lands on the
 * tvdb key, not on an orphan row under the fallback key. */
static void test_an_open_menu_follows_the_carry_over(void)
{
    test_env *env = test_env_new();
    fake_episode eps[] = {
        {1, 1, 0, "Pilot", "2025-01-10T02:00:00Z", 11, "2026-02-01T00:00:00Z", 0},
        {1, 2, 0, "Second", "2025-01-17T02:00:00Z", 12, "2026-02-02T00:00:00Z", 0},
    };
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = eps, .episode_count = 2}};
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(focus_row(core, "Season 1", "S1·E1"));
    press(core, BS_ACTION_MENU);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);

    eps[0].tvdb = 1001;
    series[0].stats = "tvdb ids";
    fake_sonarr_serve(&env->http, series, 1);
    fake_clock_advance(&env->clock, 25LL * 3600 * 1000); /* the daily full sweep */
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1001"), ms("2026-02-01T00:00:00Z"));

    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    size_t at = 0;
    while (entries && at < entries->item_count && strcmp(entries->items[at].lines[0], "Mark watched") != 0)
        at++;
    CHECK(entries && at < entries->item_count);
    for (size_t k = 0; k < at; k++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(watched_of(env, "tvdb:100:ep:1001"), 1);
    CHECK_INT(watched_of(env, "tvdb:100:s01e01"), NO_ROW);
    const bs_model_item *r = row(core, "S1·E1");
    CHECK(r && r->watched);
    test_env_free(env);
}

/* Codex R3C-2: a sync whose only change is a carry-over merge (a Watched
 * row left under the fallback key next to the tvdb key's row, as R3C-1
 * left them or a state.db from before ticket 189) still reloads what is on
 * screen: the Series page shows the Episode Watched at once. */
static void test_a_carry_over_merge_alone_reloads_the_screens(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2}};
    start_with_series(env, series, 1);
    bs_core *core = restart_with_state(env,
                                       "INSERT INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms,"
                                       " watched_at_ms) VALUES ('tvdb:100:ep:1001', 0, 300000, 2700000, 1000, NULL),"
                                       " ('tvdb:100:s01e01', 1, NULL, 2700000, 5000, 5000)",
                                       NULL);
    bs_core_tick(core);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(select_tab(core, "Season 1"));
    const bs_model_item *r = row(core, "S1·E1");
    CHECK(r && !r->watched);

    fake_clock_advance(&env->clock, 25LL * 3600 * 1000); /* the daily full sweep: the same answers */
    bs_core_tick(core);
    CHECK_INT(watched_of(env, "tvdb:100:ep:1001"), 1);
    CHECK_INT(watched_of(env, "tvdb:100:s01e01"), NO_ROW);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    r = row(core, "S1·E1");
    CHECK(r && r->watched);
    CHECK_STR(main_label(core), "Play S1·E2");
    test_env_free(env);
}

/* ---- Artwork ------------------------------------------------------------------- */

static void test_series_art_is_asked_for_through_sonarr(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.id = 7, .tvdb = 100, .title = "North of Night", .year = 2025, .poster = "p1", .fanart = "f1",
         .clearlogo = "c1", .episodes = two_files, .episode_count = 2},
        {.id = 8, .tvdb = 200, .title = "Alpha Station", .year = 2024, .no_poster = true, .episodes = one_file,
         .episode_count = 1},
        {.id = 9, .tvdb = 300, .title = "Nothing Yet", .episodes = no_files, .episode_count = 1},
    };
    start_with_series(env, series, 3);
    CHECK(fake_artwork_has(&env->artwork, "request poster sonarr:7:poster:p1 "
                                          "http://sonarr.test:8989/api/v3/mediacover/7/poster.jpg key=a1b2c3d4e5f60718293a4b5c6d7e8f90"));
    CHECK(fake_artwork_has(&env->artwork, "request fanart sonarr:7:fanart:f1 "
                                          "http://sonarr.test:8989/api/v3/mediacover/7/fanart.jpg key=a1b2c3d4e5f60718293a4b5c6d7e8f90"));
    CHECK(fake_artwork_has(&env->artwork, "request clearlogo sonarr:7:clearlogo:c1 "
                                          "http://sonarr.test:8989/api/v3/mediacover/7/clearlogo.png key=a1b2c3d4e5f60718293a4b5c6d7e8f90"));
    CHECK_INT(fake_artwork_count(&env->artwork, "request title title:tvdb:200:"), 1);
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster sonarr:9:"), 0); /* not in the Library */
    test_env_free(env);
}

/* The forget diff covers the whole catalog: a Radarr sync never forgets
 * Series art, and a Sonarr sync forgets only the Series art that went. */
static void test_one_sources_sync_never_forgets_the_others_art(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.id = 1, .tmdb = 603, .title = "The Matrix", .year = 1999, .file = "/m/m.mkv",
                            .date_added = "2026-01-01T00:00:00Z", .poster = "m1"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_series series[] = {
        {.id = 7, .tvdb = 100, .title = "North of Night", .poster = "p1", .episodes = two_files, .episode_count = 2},
        {.id = 8, .tvdb = 200, .title = "Alpha Station", .poster = "q1", .episodes = one_file, .episode_count = 1},
    };
    start_with_series(env, series, 2);
    fake_artwork_reset(&env->artwork);
    movies[0].poster = "m2";
    fake_radarr_serve_movies(&env->http, movies, 1);
    series[1].poster = "q2";
    fake_sonarr_serve(&env->http, series, 2);
    restart(env);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 2);
    CHECK(fake_artwork_has(&env->artwork, "forget radarr:1:poster:m1"));
    CHECK(fake_artwork_has(&env->artwork, "forget sonarr:8:poster:q1"));
    /* Alpha Station leaves Sonarr: its art goes, the Movie's stays. */
    fake_artwork_reset(&env->artwork);
    fake_sonarr_serve(&env->http, series, 1);
    restart(env);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 1);
    CHECK(fake_artwork_has(&env->artwork, "forget sonarr:8:poster:q2"));
    test_env_free(env);
}

/* ---- A commit half saved (ADR 0009) --------------------------------------------- */

/* Runs `sql` on a store file while the core is stopped. Frees `path`. */
static void run_sql(char *path, const char *sql)
{
    sqlite3 *db = open_db(path, SQLITE_OPEN_READWRITE);
    CHECK(sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
}

static void test_a_sync_whose_state_half_was_lost_heals_at_the_next_sync(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2}};
    start_with_series(env, series, 1);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1002"), ms("2026-02-02T00:00:00Z"));
    /* The commit reached catalog.db only. */
    test_env_stop(env);
    run_sql(bs_dirs_state_db(&env->dirs),
            "DELETE FROM episode_arrival; DELETE FROM store_info WHERE key = 'sync_mark_sonarr'");
    /* The start-up light sync (statistics unchanged) fetches it again. */
    test_env_start(env);
    bs_core_tick(env->core);
    char *u1 = fake_sonarr_episodes_url(1);
    CHECK_INT(fake_http_calls_to(&env->http, u1), 2);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1001"), ms("2026-02-01T00:00:00Z"));
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1002"), ms("2026-02-02T00:00:00Z"));
    /* Healed: the next light sync fetches nothing. */
    restart(env);
    CHECK_INT(fake_http_calls_to(&env->http, u1), 2);
    free(u1);
    test_env_free(env);
}

/* The title of the Home row holding `key`, or NULL. */
static const char *home_row_of(bs_core *core, const char *key)
{
    const bs_screen_model *m = bs_core_model(core);
    for (size_t i = 0; i < m->section_count; i++)
        for (size_t k = 0; k < m->sections[i].item_count; k++)
            if (m->sections[i].title && m->sections[i].items[k].subject.key &&
                strcmp(m->sections[i].items[k].subject.key, key) == 0)
                return m->sections[i].title;
    return NULL;
}

/* The repair writes Arrivals only (the catalog rows are the same), and
 * Home, shown from the catalog before it, gets the card (Codex R2D3,
 * ticket 202). */
static void test_a_repaired_arrival_reloads_home(void)
{
    static const fake_episode fresh[] = {{1, 1, 1001, "Pilot", "2025-01-10T02:00:00Z", 11, "2026-11-08T00:00:00Z", 0}};
    test_env *env = test_env_new();
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = fresh, .episode_count = 1}};
    bs_core *core = start_with_series(env, series, 1);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_home);
    CHECK_STR(home_row_of(core, "tvdb:100:ep:1001"), "Recently Added Episodes");
    test_env_stop(env);
    run_sql(bs_dirs_state_db(&env->dirs),
            "DELETE FROM episode_arrival; DELETE FROM store_info WHERE key = 'sync_mark_sonarr'");
    core = test_env_start(env);
    CHECK(home_row_of(core, "tvdb:100:ep:1001") == NULL); /* shown before the sync */
    bs_core_tick(core);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1001"), ms("2026-11-08T00:00:00Z"));
    CHECK_STR(home_row_of(core, "tvdb:100:ep:1001"), "Recently Added Episodes");
    test_env_free(env);
}

static void test_a_sync_whose_catalog_half_was_lost_heals_at_the_next_sync(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    start_with_series(env, series, 2);
    test_env_stop(env);
    run_sql(bs_dirs_catalog_db(&env->dirs), "DELETE FROM store_info WHERE key = 'sync_mark_sonarr'");
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_EPISODES_URL), 4); /* every Series */
    restart(env);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_EPISODES_URL), 4);
    test_env_free(env);
}

static void test_a_deleted_state_db_gets_its_arrival_back_at_the_next_sync(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2}};
    start_with_series(env, series, 1);
    test_env_stop(env);
    char *path = bs_dirs_state_db(&env->dirs);
    char *wal = bs_xasprintf("%s-wal", path), *shm = bs_xasprintf("%s-shm", path);
    CHECK(remove(path) == 0);
    remove(wal);
    remove(shm);
    free(path);
    free(wal);
    free(shm);
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_EPISODES_URL), 2);
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1001"), ms("2026-02-01T00:00:00Z"));
    CHECK_INT(episode_arrival_of(env, "tvdb:100:ep:1002"), ms("2026-02-02T00:00:00Z"));
    test_env_free(env);
}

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

static void test_an_unchanged_sonarr_sync_does_not_write_state_db(void)
{
    test_env *env = test_env_new();
    /* Every Episode has a file: a sighting without one is rewritten each
     * time (Arrival's rule), which would be a write. */
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    start_with_series(env, series, 2);
    sqlite3 *watch = open_db(bs_dirs_state_db(&env->dirs), SQLITE_OPEN_READONLY);
    int64_t before = data_version(watch);
    CHECK(before >= 0);
    restart(env);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_SERIES_URL), 2); /* it synced */
    CHECK_INT(data_version(watch), before);
    sqlite3_close(watch);
    test_env_free(env);
}

/* ---- The Episode files in a reply --------------------------------------------- */

/* One integer from catalog.db, NO_ROW without a row. */
static int64_t catalog_int(test_env *env, const char *sql, const char *key)
{
    sqlite3 *db = open_db(bs_dirs_catalog_db(&env->dirs), SQLITE_OPEN_READONLY);
    int64_t out = NO_ROW;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

/* A multi-episode file is one file: stored once, and both Episodes point
 * at it. */
static void test_a_file_shared_by_two_episodes_is_stored_once(void)
{
    test_env *env = test_env_new();
    fake_episode eps[] = {
        {1, 1, 1001, "Part one", "2025-01-10T02:00:00Z", 11, "2026-02-01T00:00:00Z", 0},
        {1, 2, 1002, "Part two", "2025-01-10T02:00:00Z", 11, "2026-02-01T00:00:00Z", 0},
        {1, 3, 1003, "Next", "2025-01-17T02:00:00Z", 12, "2026-02-02T00:00:00Z", 0},
    };
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = eps, .episode_count = 3}};
    start_with_series(env, series, 1);
    CHECK_INT(catalog_int(env, "SELECT count(*) FROM episode_file WHERE series_key = ?1", "tvdb:100"), 2);
    CHECK_INT(catalog_int(env, "SELECT count(*) FROM episode_file WHERE series_key = ?1 AND sonarr_id = 11", "tvdb:100"),
              1);
    CHECK_INT(catalog_int(env, "SELECT episode_file_id FROM episode WHERE key = ?1", "tvdb:100:ep:1001"), 11);
    CHECK_INT(catalog_int(env, "SELECT episode_file_id FROM episode WHERE key = ?1", "tvdb:100:ep:1002"), 11);
    CHECK_INT(catalog_int(env, "SELECT episode_file_id FROM episode WHERE key = ?1", "tvdb:100:ep:1003"), 12);
    test_env_free(env);
}

/* Sonarr says an Episode has a file but does not send it: nothing to play,
 * as before. */
static void test_an_episode_whose_file_is_not_in_the_reply_has_nothing_to_play(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2}};
    fake_sonarr_serve(&env->http, series, 1);
    char *url = fake_sonarr_episodes_url(1);
    fake_http_respond(&env->http, url,  200,
                      "[{\"seriesId\":1,\"tvdbId\":1001,\"episodeFileId\":11,\"seasonNumber\":1,"
                      "\"episodeNumber\":1,\"title\":\"Pilot\",\"runtime\":45,\"hasFile\":true,"
                      "\"monitored\":true,\"id\":10001},"
                      "{\"seriesId\":1,\"tvdbId\":1002,\"episodeFileId\":12,\"seasonNumber\":1,"
                      "\"episodeNumber\":2,\"title\":\"Second\",\"runtime\":45,\"hasFile\":true,"
                      "\"monitored\":true,\"id\":10002,\"episodeFile\":{\"id\":12,\"path\":\"/tv/n/2.mkv\"}}]");
    free(url);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(catalog_int(env, "SELECT count(*) FROM episode WHERE series_key = ?1", "tvdb:100"), 2);
    CHECK_INT(catalog_int(env, "SELECT episode_file_id FROM episode WHERE key = ?1", "tvdb:100:ep:1001"), 0);
    CHECK_INT(catalog_int(env, "SELECT episode_file_id FROM episode WHERE key = ?1", "tvdb:100:ep:1002"), 12);
    CHECK_INT(catalog_int(env, "SELECT count(*) FROM episode_file WHERE series_key = ?1", "tvdb:100"), 1);
    test_env_free(env);
}

/* An Episode list with no file for a Series Sonarr says has files (an
 * empty array, every record unreadable, every file left out) is taken as
 * a failed fetch: the Series keeps its last good Episodes and is asked for
 * again next time. */
static void test_an_episode_list_with_no_files_for_a_series_with_files_keeps_the_old_episodes(void)
{
    static const char *const replies[] = {
        "[]",
        "[{\"id\":10001,\"title\":\"No numbers\"}]",
        ("[{\"seriesId\":1,\"tvdbId\":1001,\"episodeFileId\":11,\"seasonNumber\":1,\"episodeNumber\":1,"
         "\"title\":\"Pilot\",\"hasFile\":true,\"id\":10001}]"),
    };
    for (size_t r = 0; r < sizeof replies / sizeof replies[0]; r++) {
        test_env *env = test_env_new();
        fake_series series[] = {{.tvdb = 100, .title = "North of Night", .episodes = two_files, .episode_count = 2}};
        start_with_series(env, series, 1);
        /* Sonarr's statistics move (so the light sync fetches), but the
         * Episode list comes back with nothing to play. */
        series[0].stats = "moved";
        fake_sonarr_serve(&env->http, series, 1);
        char *url = fake_sonarr_episodes_url(1);
        fake_http_respond(&env->http, url, 200, replies[r]);
        bs_core *core = restart(env);
        CHECK_INT(catalog_int(env, "SELECT count(*) FROM episode WHERE series_key = ?1", "tvdb:100"), 2);
        CHECK_INT(catalog_int(env, "SELECT count(*) FROM episode_file WHERE series_key = ?1", "tvdb:100"), 2);
        open_series_grid(core);
        CHECK_LABELS(grid(core), "North of Night");
        /* Its statistics were cleared, so the next sync asks again. */
        fake_sonarr_serve(&env->http, series, 1);
        restart(env);
        CHECK_INT(fake_http_calls_to(&env->http, url), 3);
        free(url);
        test_env_free(env);
    }
}

/* The start-up check's Sonarr sample files (bs_catalog_series_sample_paths):
 * one path per Series that has a file, its lowest file id, the Series in
 * sort-title order. */
static void test_one_sample_path_per_series_lowest_file_id_first(void)
{
    static const fake_episode files_12_and_11[] = {
        {1, 1, 1001, "Pilot", "2025-01-10T02:00:00Z", 12, NULL, 0},
        {1, 2, 1002, "Second", "2025-01-17T02:00:00Z", 11, NULL, 0},
    };
    test_env *env = test_env_new();
    fake_series series[] = {
        {.tvdb = 100, .title = "North of Night", .episodes = files_12_and_11, .episode_count = 2},
        {.tvdb = 300, .title = "Nothing Yet", .episodes = no_files, .episode_count = 1},
        {.tvdb = 200, .title = "Alpha Station", .episodes = one_file, .episode_count = 1},
    };
    bs_core *core = start_with_series(env, series, 3);
    bs_ptr_list paths = {0};
    bs_catalog_series_sample_paths(bs_core_library_db(core), &paths);
    CHECK_INT(paths.count, 2);
    if (paths.count == 2) {
        CHECK_STR(paths.items[0], "/tv/Alpha Station/S01E01.mkv");
        CHECK_STR(paths.items[1], "/tv/North of Night/S01E02.mkv"); /* file 11 */
    }
    bs_ptr_list_clear(&paths, free);
    test_env_free(env);
}

int main(void)
{
    RUN(test_light_sync_fetches_the_series_list_then_episodes_per_series);
    RUN(test_one_sample_path_per_series_lowest_file_id_first);
    RUN(test_the_grid_shows_only_series_with_an_episode_file);
    RUN(test_an_empty_library_says_no_series_yet);
    RUN(test_a_later_sync_refetches_only_series_whose_statistics_changed);
    RUN(test_the_sync_commits_once_every_episode_answer_is_in);
    RUN(test_a_failed_series_list_keeps_the_last_good_catalog);
    RUN(test_a_failed_episode_fetch_keeps_that_series_old_episodes);
    RUN(test_a_failed_episode_fetch_on_the_first_sync_leaves_that_series_out);
    RUN(test_a_removed_series_leaves_the_grid_but_keeps_its_watch_state);
    RUN(test_episode_arrival_is_seeded_from_the_files_date_added);
    RUN(test_an_episode_key_falls_back_and_carries_over_when_a_tvdb_id_arrives);
    RUN(test_a_carry_over_onto_an_existing_row_merges_the_two);
    RUN(test_an_open_menu_follows_the_carry_over);
    RUN(test_a_carry_over_merge_alone_reloads_the_screens);
    RUN(test_series_art_is_asked_for_through_sonarr);
    RUN(test_one_sources_sync_never_forgets_the_others_art);
    RUN(test_a_sync_whose_state_half_was_lost_heals_at_the_next_sync);
    RUN(test_a_sync_whose_catalog_half_was_lost_heals_at_the_next_sync);
    RUN(test_a_repaired_arrival_reloads_home);
    RUN(test_a_deleted_state_db_gets_its_arrival_back_at_the_next_sync);
    RUN(test_an_unchanged_sonarr_sync_does_not_write_state_db);
    RUN(test_a_file_shared_by_two_episodes_is_stored_once);
    RUN(test_an_episode_whose_file_is_not_in_the_reply_has_nothing_to_play);
    RUN(test_an_episode_list_with_no_files_for_a_series_with_files_keeps_the_old_episodes);
    return test_report();
}
