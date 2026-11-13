/* The bench script's Home phases against the real core, on Homes shaped
 * like the Household's (linuxbox, 2026-11-13: a Continue Watching row of a
 * few cards, Recently Added Episodes, Recently Added Movies, no Next Up).
 * There the home-scroll's held Left ran past the row's first card on to the
 * rail, and the closed-loop check before home-fanart stopped the run at step
 * 15 (ticket 85's check; the open-loop script had measured the rail
 * without noticing). The script now lets the hold go at the first card and
 * its fanart moves have no Left (bench_rules.h); these drive the core with
 * the same Actions, timings and repeat, polling the way the loop does. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "core/tunables.h"
#include "harness.h"
#include "ui/bench_rules.h"

#define NOW 1794182400000LL /* the fake Clock's wall time */
#define DAY (24LL * 60 * 60 * 1000)
#define OLD "2026-01-01T00:00:00Z"
#define POLL_MS 16 /* the loop polls the bench every pass: a frame apart while anything moves */

static fake_episode ep_pool[64];
static size_t ep_used;

static const char *days_ago(int days)
{
    static char pool[64][32];
    static size_t next;
    char *b = pool[next++ % 64];
    time_t t = (time_t)((NOW - (int64_t)days * DAY) / 1000);
    strftime(b, 32, "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
    return b;
}

static fake_series a_series(long long tvdb, const char *title, int count, const char *added)
{
    fake_episode *eps = &ep_pool[ep_used];
    ep_used += (size_t)count;
    for (int i = 0; i < count; i++)
        eps[i] = (fake_episode){1, i + 1, tvdb * 100 + i + 1, "Ep", "2025-01-01T02:00:00Z", tvdb * 100 + i + 1, added, 50};
    return (fake_series){.tvdb = tvdb, .title = title, .year = 2025, .poster = "p", .fanart = "f", .episodes = eps,
                         .episode_count = (size_t)count};
}

/* A Home with `cw` Movies in Continue Watching, five Recently Added Movies
 * and, when `episodes`, two Recently Added Episodes. */
static bs_core *home_like(test_env *env, int cw, bool episodes)
{
    static char names[40][16];
    fake_movie movies[40];
    int n = cw + 5;
    for (int i = 0; i < n; i++) {
        snprintf(names[i], sizeof names[i], "M%02d", i);
        movies[i] = (fake_movie){.tmdb = 100 + i, .title = names[i], .year = 2020, .file = "/movies/x.mkv",
                                 .date_added = i >= cw ? days_ago(i - cw + 1) : OLD};
    }
    ep_used = 0;
    fake_series series[] = {a_series(10, "Fresh", 3, days_ago(1)), a_series(20, "Fresh2", 2, days_ago(2))};
    fake_radarr_serve_movies(&env->http, movies, (size_t)n);
    fake_sonarr_serve(&env->http, series, episodes ? 2 : 0);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_env_stop(env);
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL);
    free(path);
    for (int i = 0; i < cw; i++) {
        char *sql = bs_xasprintf("INSERT OR REPLACE INTO watch_state (key, watched, resume_ms, duration_ms, "
                                 "last_played_ms) VALUES ('tmdb:%d', 0, 600000, 3000000, %lld);",
                                 100 + i, (long long)(NOW - (i + 1) * DAY));
        CHECK(sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK);
        free(sql);
    }
    sqlite3_close(db);
    core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

typedef struct run {
    test_env *env;
    bs_core *core;
    bool hold_in_row;
    bool reached_rail;
} run;

/* Time passes; the core's deadlines run (the Input Mapper's repeat) and,
 * every POLL_MS, the bench's poll lets a guarded hold go. */
static void pass(run *r, int64_t ms)
{
    for (int64_t i = 0; i < ms; i++) {
        fake_clock_advance(&r->env->clock, 1);
        if (i % POLL_MS == 0 && r->hold_in_row && bs_bench_hold_left_done(bs_core_model(r->core))) {
            bs_core_on_held_action(r->core, "bench", BS_ACTION_LEFT, false);
            r->hold_in_row = false;
        }
        int64_t dl = bs_core_next_deadline_ms(r->core);
        if (dl >= 0 && r->env->clock.monotonic_ms >= dl)
            bs_core_tick(r->core);
        r->reached_rail |= bs_core_model(r->core)->rail.focused;
    }
}

static void tap(run *r, bs_action a)
{
    bs_core_on_action(r->core, &(bs_action_event){.action = a, .phase = BS_ACTION_PRESS});
    bs_core_on_action(r->core, &(bs_action_event){.action = a, .phase = BS_ACTION_RELEASE});
    r->reached_rail |= bs_core_model(r->core)->rail.focused;
}

static bool is_home(run *r, char *saw, size_t n)
{
    return bs_bench_expect_check(bs_core_model(r->core), BS_BENCH_EXPECT_HOME, saw, n);
}

/* build_script's home-scroll and home-fanart, at k = 1. `old` runs the
 * script as it was (Left held for its full time, Lefts among the fanart
 * moves). Returns whether the check before home-fanart held. */
static bool home_phases(run *r, bool old)
{
    for (int i = 0; i < 6; i++) {
        tap(r, BS_ACTION_RIGHT);
        pass(r, 300);
    }
    pass(r, 400);
    bs_core_on_held_action(r->core, "bench", BS_ACTION_RIGHT, true);
    pass(r, 2600);
    bs_core_on_held_action(r->core, "bench", BS_ACTION_RIGHT, false);
    pass(r, 600);
    if (old || !bs_bench_hold_left_done(bs_core_model(r->core))) {
        bs_core_on_held_action(r->core, "bench", BS_ACTION_LEFT, true);
        r->hold_in_row = !old;
    }
    pass(r, 1600);
    r->hold_in_row = false;
    bs_core_on_held_action(r->core, "bench", BS_ACTION_LEFT, false);
    pass(r, 600);
    char saw[160];
    bool before_fanart = is_home(r, saw, sizeof saw);
    static const bs_action old_fan[] = {BS_ACTION_DOWN, BS_ACTION_RIGHT, BS_ACTION_RIGHT, BS_ACTION_UP,
                                        BS_ACTION_RIGHT, BS_ACTION_DOWN,  BS_ACTION_LEFT,  BS_ACTION_DOWN,
                                        BS_ACTION_LEFT,  BS_ACTION_UP,    BS_ACTION_UP};
    const bs_action *fan = old ? old_fan : bs_bench_fanart_moves;
    size_t n = old ? sizeof old_fan / sizeof old_fan[0] : bs_bench_fanart_move_count;
    for (size_t i = 0; i < n; i++) {
        tap(r, fan[i]);
        pass(r, 900);
    }
    return before_fanart;
}

/* The script as it was, on linuxbox's shape: the hold reaches the rail. */
static void test_the_old_script_reached_the_rail_on_a_short_row(void)
{
    test_env *env = test_env_new();
    run r = {.env = env, .core = home_like(env, 3, true)};
    CHECK(!home_phases(&r, true));
    CHECK(r.reached_rail);
    test_env_free(env);
}

/* Now: on every row length up to the cap, with and without the Episodes
 * row, the check before home-fanart holds, focus never reaches the rail in
 * either phase, and the way to Movies still finds the rail's Movies. */
static void test_home_phases_stay_off_the_rail_whatever_the_rows(void)
{
    static const int lengths[] = {1, 2, 3, 5, 8, 11, 12, 15, 20};
    for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; i++)
        for (int episodes = 0; episodes < 2; episodes++) {
            test_env *env = test_env_new();
            run r = {.env = env, .core = home_like(env, lengths[i], episodes)};
            char saw[160];
            CHECK_AT(is_home(&r, saw, sizeof saw), __FILE__, __LINE__, "%d cards: not Home at the start (%s)",
                     lengths[i], saw);
            bool ok = home_phases(&r, false);
            CHECK_AT(ok, __FILE__, __LINE__, "%d cards%s: the check before home-fanart fails", lengths[i],
                     episodes ? ", Episodes row" : "");
            CHECK_AT(!r.reached_rail, __FILE__, __LINE__, "%d cards%s: focus reached the rail", lengths[i],
                     episodes ? ", Episodes row" : "");
            for (int k = 0; k < 40; k++)
                tap(&r, BS_ACTION_LEFT);
            tap(&r, BS_ACTION_DOWN);
            CHECK_AT(bs_bench_expect_check(bs_core_model(r.core), BS_BENCH_EXPECT_RAIL_MOVIES, saw, sizeof saw),
                     __FILE__, __LINE__, "%d cards: not on the rail's Movies (%s)", lengths[i], saw);
            test_env_free(env);
        }
}

int main(void)
{
    RUN(test_the_old_script_reached_the_rail_on_a_short_row);
    RUN(test_home_phases_stay_off_the_rail_whatever_the_rows);
    return test_report();
}
