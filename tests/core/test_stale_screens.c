/* Hidden screens go stale (batch 12 step 4, ADR 0013): a data change
 * reloads the content screen and an overlay over it at once; a screen
 * under another one, or a parked section root, only records the change and
 * reloads as it is shown again. Counted with bs_core_reload_count, checked
 * on the Screen Model. Driven through Actions, fake Radarr/Sonarr answers,
 * Player events and the fake Clock. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/timefmt.h"
#include "harness.h"
#include "series_helpers.h"

#define NOW 1794182400000LL /* the fake Clock's wall time at start, 2026-11-09T00:00:00Z */
#define MIN_MS 60000LL
#define QUICK (15 * MIN_MS)
#define DAY_MS (24 * 60 * MIN_MS)

#define RADARR_HISTORY "http://radarr.test:7878/api/v3/history/since"
#define SONARR_HISTORY "http://sonarr.test:8989/api/v3/history/since"
#define MOVIES_ROW "Recently Added Movies"

/* ---- Driving it ------------------------------------------------------------ */

static uint64_t reloads(bs_core *core) { return bs_core_reload_count(core); }
static size_t calls_to_movies(test_env *env) { return fake_http_calls_to(&env->http, FAKE_RADARR_MOVIES_URL); }

static void advance(test_env *env, int64_t ms)
{
    fake_clock_advance(&env->clock, ms);
    bs_core_tick(env->core);
}

static const char *days_ago(double days)
{
    static char pool[64][32];
    static size_t next;
    char *out = pool[next++ % 64];
    struct tm tm;
    bs_gmtime((NOW - (int64_t)(days * DAY_MS)) / 1000, &tm);
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return out;
}

static fake_movie movie(long long id, const char *title, double added_days_ago)
{
    return (fake_movie){.id = id, .tmdb = 600 + id, .title = title, .year = 2020, .file = "/movies/x.mkv",
                        .date_added = days_ago(added_days_ago)};
}

static void history(test_env *env, const char *radarr, const char *sonarr)
{
    fake_http_respond(&env->http, RADARR_HISTORY "*", 200, radarr);
    fake_http_respond(&env->http, SONARR_HISTORY "*", 200, sonarr);
}

/* The next quick check finds an import on Radarr (and on Sonarr when
 * `sonarr`): each escalates to a light sync of its source. */
static void quick_check_with_news(test_env *env, bool radarr, bool sonarr)
{
    static char imported[96];
    char date[32];
    bs_format_iso8601(env->clock.wall_ms + QUICK - MIN_MS, date, sizeof date);
    snprintf(imported, sizeof imported, "[{\"eventType\":\"downloadFolderImported\",\"date\":\"%s\"}]", date);
    history(env, radarr ? imported : "[]", sonarr ? imported : "[]");
    advance(env, QUICK);
    history(env, "[]", "[]");
}

/* A Series of `count` Season 1 Episodes with files added `days` ago, on
 * the share as share/<title>/S01Enn.mkv. */
static fake_episode ep_pool[64];
static size_t ep_used;
static fake_series a_series(test_env *env, long long id, long long tvdb, const char *title, int count, double days)
{
    fake_episode *eps = &ep_pool[ep_used];
    ep_used = (ep_used + (size_t)count) % 48;
    for (int i = 0; i < count; i++) {
        eps[i] = (fake_episode){1, i + 1, tvdb * 100 + i + 1, NULL, "2025-01-01T02:00:00Z", tvdb * 100 + i + 1,
                                days_ago(days), 45};
        char *rel = bs_xasprintf("share/%s/S01E%02d.mkv", title, i + 1);
        test_env_write(env, rel, "not really a video", 0644);
        free(rel);
    }
    return (fake_series){.id = id, .tvdb = tvdb, .title = title, .year = 2025, .episodes = eps,
                         .episode_count = (size_t)count};
}

/* Movies C, B, A arrived 4, 3 and 2 days ago (Recently Added Movies reads
 * A | B | C), the Show's two Episodes 1 day ago; every file is on the share. */
static fake_movie abc[4];
static fake_series show[1];
static bs_core *start_home(test_env *env)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n[playback]\nauto_play = false\n",
                              test_minimal_config, env->share_dir, env->share_dir);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    test_env_write(env, "share/x.mkv", "not really a video", 0644);
    abc[0] = movie(1, "A", 2);
    abc[1] = movie(2, "B", 3);
    abc[2] = movie(3, "C", 4);
    abc[3] = movie(4, "D", 0);
    show[0] = a_series(env, 1, 81, "Show", 2, 1);
    fake_radarr_serve_movies(&env->http, abc, 3);
    fake_sonarr_serve(&env->http, show, 1);
    history(env, "[]", "[]");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* A Home row by its heading, or NULL. */
static const bs_model_section *home_row(bs_core *core, const char *title)
{
    const bs_screen_model *m = model(core);
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].kind == BS_SECTION_ROW && m->sections[i].title && strcmp(m->sections[i].title, title) == 0)
            return &m->sections[i];
    return NULL;
}

static bool row_has(bs_core *core, const char *title, const char *key)
{
    const bs_model_section *s = home_row(core, title);
    for (size_t i = 0; s && i < s->item_count; i++)
        if (s->items[i].subject.key && strcmp(s->items[i].subject.key, key) == 0)
            return true;
    return false;
}

static void player(bs_core *core, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number});
}

/* The file is open: `duration` seconds, first frame shown. */
static void loaded(bs_core *core, double duration)
{
    player(core, BS_PLAYER_DURATION, duration);
    player(core, BS_PLAYER_LOADED, 1080);
}

static void play_to(bs_core *core, double s, double duration)
{
    player(core, BS_PLAYER_TIME_POS, s);
    player(core, BS_PLAYER_PERCENT_POS, s * 100.0 / duration);
}

/* ---- Tests ------------------------------------------------------------------ */

static void test_a_mark_on_a_page_reloads_only_the_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    test_open_section(core, BS_RAIL_MOVIES); /* Home parked */
    CHECK_STR(focused_line(core), "A");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    uint64_t before = reloads(core);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Mark watched");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(reloads(core) - before, 1); /* the page; not the grid beneath, nor Home */
    press(core, BS_ACTION_BACK);
    CHECK_INT(reloads(core) - before, 2); /* the grid, as it is shown */
    CHECK(grid_item(core, "tmdb:601") && grid_item(core, "tmdb:601")->watched);
    test_env_free(env);
}

static void test_a_parked_root_reloads_when_its_section_is_opened(void)
{
    test_env *env = test_env_new();
    start_home(env);
    /* A has a Resume Point from an earlier session. */
    bs_core *core = restart_with_state(env,
                                       "INSERT INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms)"
                                       " VALUES (?1, 0, 600000, 3000000, 1794100000000)",
                                       "tmdb:601");
    bs_core_tick(core);
    CHECK(row_has(core, "Continue Watching", "tmdb:601"));
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK_STR(focused_line(core), "A");
    uint64_t before = reloads(core);
    CHECK(menu_choose(core, "Mark watched"));
    CHECK_INT(reloads(core) - before, 1); /* the grid */
    CHECK(grid_item(core, "tmdb:601")->watched);
    test_open_section(core, BS_RAIL_HOME);
    CHECK_INT(reloads(core) - before, 2); /* Home, as its section is opened */
    CHECK(!row_has(core, "Continue Watching", "tmdb:601"));
    test_env_free(env);
}

static void test_several_changes_while_hidden_are_one_reload(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    test_open_section(core, BS_RAIL_MOVIES);
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_RIGHT);
    uint64_t before = reloads(core);
    for (int i = 0; i < 3; i++)
        press(core, BS_ACTION_SELECT); /* watched, unwatched, watched */
    CHECK_INT(reloads(core) - before, 3); /* the page, each time */
    press(core, BS_ACTION_BACK);
    CHECK_INT(reloads(core) - before, 4); /* the grid, once */
    CHECK(grid_item(core, "tmdb:601")->watched);
    test_env_free(env);
}

static void test_the_screen_under_the_menu_reloads_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    test_open_section(core, BS_RAIL_MOVIES);
    press(core, BS_ACTION_MENU);
    CHECK(model(core)->overlay.active);
    fake_radarr_serve_movies(&env->http, abc, 4); /* D arrives */
    uint64_t before = reloads(core);
    quick_check_with_news(env, true, false);
    CHECK_INT(calls_to_movies(env), 2);
    CHECK(model(core)->overlay.active);
    CHECK(grid_item(core, "tmdb:604") != NULL);
    CHECK_INT(reloads(core) - before, 2); /* the grid and the Menu; parked Home waits */
    test_env_free(env);
}

static void test_a_sync_during_playback_reloads_nothing_until_it_ends(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    press(core, BS_ACTION_DOWN); /* Recently Added Movies */
    CHECK_STR(focused_line(core), "A");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    press(core, BS_ACTION_SELECT); /* Play */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    loaded(core, 5400);
    fake_radarr_serve_movies(&env->http, abc, 4); /* D arrives */
    quick_check_with_news(env, true, false);      /* its light sync waits for the film */
    uint64_t before = reloads(core);
    press(core, BS_ACTION_PLAY_PAUSE); /* a pause lets it start; it commits at once */
    bs_core_tick(core);
    CHECK_INT(calls_to_movies(env), 2);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(reloads(core) - before, 0);
    press(core, BS_ACTION_PLAY_PAUSE); /* playing on */
    CHECK_INT(reloads(core) - before, 0);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(reloads(core) - before, 1); /* the page */
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(reloads(core) - before, 2); /* Home */
    CHECK_LABELS(home_row(core, MOVIES_ROW), "D | A | B | C");
    test_env_free(env);
}

static void test_playback_reloads_the_page_beneath_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    CHECK(open_series(core, "tvdb:81"));
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK_STR(main_label(core), "Play S1·E1");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    loaded(core, 2700);
    play_to(core, 2500, 2700); /* past the watched threshold */
    show[0] = a_series(env, 1, 81, "Show", 3, 1); /* a third Episode */
    fake_sonarr_serve(&env->http, show, 1);
    quick_check_with_news(env, false, true);
    press(core, BS_ACTION_PLAY_PAUSE);
    bs_core_tick(core);
    CHECK_INT(fake_http_calls_to(&env->http, FAKE_SONARR_SERIES_URL), 2); /* the sync ran */
    press(core, BS_ACTION_PLAY_PAUSE); /* playing on */
    uint64_t before = reloads(core);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(reloads(core) - before, 1); /* the page beneath, once */
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK_STR(focused_line(core), "Play S1·E2"); /* ticket 14: the button moved on, focus on it */
    CHECK(row(core, "S1·E3") != NULL);
    test_env_free(env);
}

static void test_a_section_switch_from_a_page_reloads_only_the_root_it_shows(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    const bs_model_section *episodes = home_row(core, "Recently Added Episodes");
    CHECK(episodes != NULL && episodes->item_count == 1);
    press(core, BS_ACTION_SELECT); /* the Show's card: its Series page */
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK(mark_row(core, "Season 1", "S1·E1"));
    uint64_t before = reloads(core);
    press(core, BS_ACTION_SEARCH);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK_INT(reloads(core) - before, 0); /* Home is parked stale, not reloaded on the way */
    press(core, BS_ACTION_BACK);          /* back to Home: now it reloads */
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(reloads(core) - before, 1);
    test_env_free(env);
}

int main(void)
{
    RUN(test_a_mark_on_a_page_reloads_only_the_page);
    RUN(test_a_parked_root_reloads_when_its_section_is_opened);
    RUN(test_several_changes_while_hidden_are_one_reload);
    RUN(test_the_screen_under_the_menu_reloads_at_once);
    RUN(test_a_sync_during_playback_reloads_nothing_until_it_ends);
    RUN(test_playback_reloads_the_page_beneath_once);
    RUN(test_a_section_switch_from_a_page_reloads_only_the_root_it_shows);
    return test_report();
}
