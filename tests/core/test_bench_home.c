/* The bench script's Home phases against the real core, on Homes shaped
 * like the Household's (linuxbox, 2026-11-13: a Continue Watching row of a
 * few cards, Recently Added Episodes, Recently Added Movies, no Next Up).
 * There the home-scroll's held Left ran past the row's first card on to the
 * rail, and the closed-loop check before home-fanart stopped the run at step
 * 15 (ticket 85's check; the open-loop script had measured the rail
 * without noticing). The script now lets the hold go at the first card and
 * its fanart moves have no Left (bench_rules.h); these drive the core with
 * the same Actions, timings and repeat, polling the way the loop does.
 * Ticket 161 (winbox: Continue Watching of one card): home-scroll now
 * goes Down to the first row long enough to scroll (bs_bench_scroll_row),
 * or is skipped when there is none. */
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

/* A Home with `cw` Movies in Continue Watching, `recent` Recently Added
 * Movies and, when `episodes`, two Recently Added Episodes. */
static bs_core *home_like(test_env *env, int cw, int recent, bool episodes)
{
    static char names[40][16];
    fake_movie movies[40];
    int n = cw + recent;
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
    bool in_scroll;   /* home-scroll is running */
    int scroll_moves; /* focus changes during it */
    bs_focus last;
    bool hitch_at_card1; /* the loop hitches 400 ms once focus reaches the row's second card in the Left hold */
    bool hitched;
} run;

static void watch(run *r)
{
    const bs_screen_model *m = bs_core_model(r->core);
    r->reached_rail |= m->rail.focused;
    if (r->in_scroll && (m->focus.section != r->last.section || m->focus.item != r->last.item))
        r->scroll_moves++;
    r->last = m->focus;
}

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
        watch(r);
        const bs_screen_model *m = bs_core_model(r->core);
        if (r->hitch_at_card1 && !r->hitched && r->hold_in_row && !m->rail.focused && m->focus.item == 1) {
            /* A 400 ms frame, then the loop's next pass: the bench's poll,
             * then the core's tick, where the Input Mapper catches up on
             * the repeats it missed (ticket 235). */
            r->hitched = true;
            fake_clock_advance(&r->env->clock, 400);
            if (bs_bench_hold_left_done(bs_core_model(r->core))) {
                bs_core_on_held_action(r->core, "bench", BS_ACTION_LEFT, false);
                r->hold_in_row = false;
            }
            bs_core_tick(r->core);
            watch(r);
        }
    }
}

static void tap(run *r, bs_action a)
{
    bs_core_on_action(r->core, &(bs_action_event){.action = a, .phase = BS_ACTION_PRESS});
    bs_core_on_action(r->core, &(bs_action_event){.action = a, .phase = BS_ACTION_RELEASE});
    watch(r);
}

static bool is_home(run *r, char *saw, size_t n)
{
    return bs_bench_expect_check(bs_core_model(r->core), BS_BENCH_EXPECT_HOME, saw, n);
}

typedef enum script {
    SCRIPT_BEFORE_160, /* Left held its full time, Lefts among the fanart moves */
    SCRIPT_BEFORE_161, /* home-scroll on whatever row focus starts on */
    SCRIPT_NOW,        /* Down to the first row long enough (bs_bench_scroll_row), else skipped */
} script;

/* What home_phases saw. */
typedef struct outcome {
    bool before_fanart; /* the check before home-fanart held */
    bool skipped;       /* home-scroll skipped: no row long enough */
    int row;            /* the row home-scroll ran on */
    size_t row_cards;
} outcome;

/* build_script's home-scroll and home-fanart, at k = 1, as `sc` had them. */
static outcome home_phases(run *r, script sc)
{
    outcome o = {.row = 0};
    bool old = sc == SCRIPT_BEFORE_160;
    if (sc == SCRIPT_NOW) {
        const bs_screen_model *m = bs_core_model(r->core);
        o.row = bs_bench_scroll_row(m);
        o.skipped = o.row < 0;
        if (!o.skipped) {
            int downs = bs_bench_downs_to_row(m, o.row);
            CHECK(downs >= 0);
            for (int i = 0; i < downs; i++)
                tap(r, BS_ACTION_DOWN);
            CHECK_INT(bs_bench_downs_to_row(bs_core_model(r->core), o.row), 0);
        }
        pass(r, 1000);
    }
    if (!o.skipped) {
        o.row_cards = bs_core_model(r->core)->sections[o.row].item_count;
        r->in_scroll = true;
        r->last = bs_core_model(r->core)->focus;
        for (int i = 0; i < 6; i++) {
            tap(r, BS_ACTION_RIGHT);
            pass(r, 300);
        }
        pass(r, 400);
        bs_core_on_held_action(r->core, "bench", BS_ACTION_RIGHT, true);
        pass(r, 2600);
        bs_core_on_held_action(r->core, "bench", BS_ACTION_RIGHT, false);
        pass(r, 600);
        if (old) {
            bs_core_on_held_action(r->core, "bench", BS_ACTION_LEFT, true);
        } else if (!bs_bench_hold_left_done(bs_core_model(r->core))) {
            bs_core_on_held_action_watched(r->core, "bench", BS_ACTION_LEFT); /* as bench.c's S_HELD_GUARDED */
            r->hold_in_row = true;
        }
        pass(r, 1600);
        r->hold_in_row = false;
        bs_core_on_held_action(r->core, "bench", BS_ACTION_LEFT, false);
        r->in_scroll = false;
        pass(r, 600);
    }
    char saw[160];
    o.before_fanart = is_home(r, saw, sizeof saw);
    static const bs_action old_fan[] = {BS_ACTION_DOWN, BS_ACTION_RIGHT, BS_ACTION_RIGHT, BS_ACTION_UP,
                                        BS_ACTION_RIGHT, BS_ACTION_DOWN,  BS_ACTION_LEFT,  BS_ACTION_DOWN,
                                        BS_ACTION_LEFT,  BS_ACTION_UP,    BS_ACTION_UP};
    const bs_action *fan = old ? old_fan : bs_bench_fanart_moves;
    size_t n = old ? sizeof old_fan / sizeof old_fan[0] : bs_bench_fanart_move_count;
    for (size_t i = 0; i < n; i++) {
        tap(r, fan[i]);
        pass(r, 900);
    }
    return o;
}

/* The script before ticket 160, on linuxbox's shape: the hold reaches the
 * rail. */
static void test_the_old_script_reached_the_rail_on_a_short_row(void)
{
    test_env *env = test_env_new();
    run r = {.env = env, .core = home_like(env, 3, 5, true)};
    CHECK(!home_phases(&r, SCRIPT_BEFORE_160).before_fanart);
    CHECK(r.reached_rail);
    test_env_free(env);
}

/* Ticket 161, winbox's shape: Continue Watching of one card first. The
 * script before ran home-scroll there and moved nothing (no frames to
 * judge); now it goes Down to Recently Added Movies and scrolls it. */
static void test_home_scroll_scrolls_a_row_when_the_first_has_one_card(void)
{
    for (int sc = SCRIPT_BEFORE_161; sc <= SCRIPT_NOW; sc++) {
        test_env *env = test_env_new();
        run r = {.env = env, .core = home_like(env, 1, 15, true)};
        outcome o = home_phases(&r, (script)sc);
        CHECK(o.before_fanart);
        CHECK(!r.reached_rail);
        if (sc == SCRIPT_BEFORE_161) {
            CHECK_INT(r.scroll_moves, 0); /* winbox: "no continuous frames were drawn" */
        } else {
            CHECK(!o.skipped);
            CHECK_INT((int)o.row_cards, 15);
            CHECK(o.row > 0);
            /* 6 taps, the Right hold to the 15th card (8), the Left hold's 11. */
            CHECK_INT(r.scroll_moves, 6 + 8 + 11);
        }
        test_env_free(env);
    }
}

/* No Home row long enough: home-scroll is skipped, home-fanart runs from
 * where focus is and the way to Movies still finds the rail's Movies. */
static void test_home_scroll_is_skipped_without_a_long_row(void)
{
    test_env *env = test_env_new();
    run r = {.env = env, .core = home_like(env, 1, BS_BENCH_SCROLL_ROW_MIN - 1, true)};
    outcome o = home_phases(&r, SCRIPT_NOW);
    CHECK(o.skipped);
    CHECK_INT(r.scroll_moves, 0);
    CHECK(o.before_fanart);
    CHECK(!r.reached_rail);
    for (int k = 0; k < 40; k++)
        tap(&r, BS_ACTION_LEFT);
    tap(&r, BS_ACTION_DOWN);
    char saw[160];
    CHECK(bs_bench_expect_check(bs_core_model(r.core), BS_BENCH_EXPECT_RAIL_MOVIES, saw, sizeof saw));
    test_env_free(env);
}

/* On every Continue Watching length up to the cap, with a short and a long
 * Recently Added Movies, with and without the Episodes row: home-scroll
 * runs on the first row of BS_BENCH_SCROLL_ROW_MIN cards or more and moves
 * focus all through both holds, or is skipped when there is none; the
 * check before home-fanart holds, focus never reaches the rail in either
 * phase, and the way to Movies still finds the rail's Movies. */
static void test_home_phases_stay_off_the_rail_whatever_the_rows(void)
{
    static const int lengths[] = {1, 2, 3, 5, 8, 11, 12, 15, 20};
    static const int recents[] = {5, 13};
    for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; i++)
        for (size_t j = 0; j < sizeof recents / sizeof recents[0]; j++)
            for (int episodes = 0; episodes < 2; episodes++) {
                int cw = lengths[i], recent = recents[j];
                test_env *env = test_env_new();
                run r = {.env = env, .core = home_like(env, cw, recent, episodes)};
                char saw[160];
                CHECK_AT(is_home(&r, saw, sizeof saw), __FILE__, __LINE__, "%d+%d cards: not Home at the start (%s)",
                         cw, recent, saw);
                outcome o = home_phases(&r, SCRIPT_NOW);
                const char *ep = episodes ? ", Episodes row" : "";
                bool long_row = cw >= BS_BENCH_SCROLL_ROW_MIN || recent >= BS_BENCH_SCROLL_ROW_MIN;
                CHECK_AT(o.skipped == !long_row, __FILE__, __LINE__, "%d+%d cards%s: skipped %d", cw, recent, ep,
                         o.skipped);
                if (!o.skipped) {
                    int len = (int)o.row_cards;
                    CHECK_AT(len == (cw >= BS_BENCH_SCROLL_ROW_MIN ? cw : recent), __FILE__, __LINE__,
                             "%d+%d cards%s: scrolled a row of %d", cw, recent, ep, len);
                    /* Taps and the Right hold to the last card, the Left hold's 11 back. */
                    CHECK_AT(r.scroll_moves == (len - 1) + 11, __FILE__, __LINE__, "%d+%d cards%s: %d moves", cw,
                             recent, ep, r.scroll_moves);
                }
                CHECK_AT(o.before_fanart, __FILE__, __LINE__, "%d+%d cards%s: the check before home-fanart fails", cw,
                         recent, ep);
                CHECK_AT(!r.reached_rail, __FILE__, __LINE__, "%d+%d cards%s: focus reached the rail", cw, recent, ep);
                for (int k = 0; k < 40; k++)
                    tap(&r, BS_ACTION_LEFT);
                tap(&r, BS_ACTION_DOWN);
                CHECK_AT(bs_bench_expect_check(bs_core_model(r.core), BS_BENCH_EXPECT_RAIL_MOVIES, saw, sizeof saw),
                         __FILE__, __LINE__, "%d+%d cards%s: not on the rail's Movies (%s)", cw, recent, ep, saw);
                test_env_free(env);
            }
}

/* Ticket 235: the loop hitches for 400 ms just as the guarded Left hold
 * reaches the row's second card. The next tick's catch-up repeats must not
 * carry focus past the first card on to the rail. */
static void test_a_hitch_at_the_second_card_does_not_carry_the_left_hold_to_the_rail(void)
{
    test_env *env = test_env_new();
    run r = {.env = env, .core = home_like(env, 12, 5, true), .hitch_at_card1 = true};
    outcome o = home_phases(&r, SCRIPT_NOW);
    CHECK(!o.skipped);
    CHECK(r.hitched);
    CHECK(!r.reached_rail);
    CHECK(o.before_fanart);
    test_env_free(env);
}

int main(void)
{
    RUN(test_the_old_script_reached_the_rail_on_a_short_row);
    RUN(test_home_scroll_scrolls_a_row_when_the_first_has_one_card);
    RUN(test_home_scroll_is_skipped_without_a_long_row);
    RUN(test_home_phases_stay_off_the_rail_whatever_the_rows);
    RUN(test_a_hitch_at_the_second_card_does_not_carry_the_left_hold_to_the_rail);
    return test_report();
}
