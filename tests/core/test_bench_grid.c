/* The bench script's movies-grid phase against the real core, on a large
 * Movies grid (ticket 163). Its End and Home taps (the first and last
 * Actions) did nothing when the script was written and on next20
 * (47e22c9); batch 12 (4ce3949) made them jump to the grid's last and
 * first posters, which widened the rows the phase scrolled through (cards
 * shown 707 to about 900 on the dev box). They are gone from
 * bs_bench_grid_moves; these drive its moves with the bench's Actions,
 * timings and the Input Mapper's repeat, then fast-scroll's unmeasured
 * steps and their closed-loop checks. */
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
#define MOVIES 1000
#define COLS BS_POSTER_GRID_COLUMNS

/* MOVIES Movies, "Movie 0001" ... in A-Z order; the last five arrived
 * recently, so Home has cards (the bench starts from Home). */
static bs_core *a_library(test_env *env)
{
    fake_movie *movies = bs_xcalloc(MOVIES, sizeof *movies);
    char **titles = bs_xcalloc(MOVIES, sizeof *titles);
    static char recent[5][32];
    for (int i = 0; i < 5; i++) {
        time_t t = (time_t)((NOW - (int64_t)(i + 1) * DAY) / 1000);
        strftime(recent[i], sizeof recent[i], "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
    }
    for (int i = 0; i < MOVIES; i++) {
        titles[i] = bs_xasprintf("Movie %04d", i + 1);
        movies[i] = (fake_movie){.tmdb = 1000 + i, .title = titles[i], .year = 2000, .file = "/m/x.mkv",
                                 .date_added = i >= MOVIES - 5 ? recent[MOVIES - 1 - i] : "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&env->http, movies, MOVIES);
    for (int i = 0; i < MOVIES; i++)
        free(titles[i]);
    free(titles);
    free(movies);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

typedef struct run {
    test_env *env;
    bs_core *core;
    bool watching;
    int min_row, max_row; /* the grid rows focus was on while watching */
    bool off_grid;        /* focus left the grid's posters while watching (other than the strip) */
} run;

static void watch(run *r)
{
    if (!r->watching)
        return;
    const bs_screen_model *m = bs_core_model(r->core);
    const bs_model_section *g = m->focus.section >= 0 && (size_t)m->focus.section < m->section_count
                                    ? &m->sections[m->focus.section]
                                    : NULL;
    if (g && g->kind == BS_SECTION_GRID && m->focus.item >= 0) {
        int row = m->focus.item / COLS;
        r->min_row = row < r->min_row ? row : r->min_row;
        r->max_row = row > r->max_row ? row : r->max_row;
    } else if (!g || g->kind != BS_SECTION_LETTER_STRIP) {
        r->off_grid = true;
    }
}

static void pass(run *r, int64_t ms)
{
    for (int64_t i = 0; i < ms; i++) {
        fake_clock_advance(&r->env->clock, 1);
        int64_t dl = bs_core_next_deadline_ms(r->core);
        if (dl >= 0 && r->env->clock.monotonic_ms >= dl)
            bs_core_tick(r->core);
        watch(r);
    }
}

static void tap(run *r, bs_action a)
{
    bs_core_on_action(r->core, &(bs_action_event){.action = a, .phase = BS_ACTION_PRESS});
    bs_core_on_action(r->core, &(bs_action_event){.action = a, .phase = BS_ACTION_RELEASE});
    watch(r);
}

static bool expect(run *r, bs_bench_expect e, const char *what)
{
    char saw[160];
    bool ok = bs_bench_expect_check(bs_core_model(r->core), e, saw, sizeof saw);
    CHECK_AT(ok, __FILE__, __LINE__, "%s: expected %s; %s", what, bs_bench_expect_name(e), saw);
    return ok;
}

static int focused_row(run *r)
{
    const bs_screen_model *m = bs_core_model(r->core);
    return m->focus.item >= 0 ? m->focus.item / COLS : -1;
}

/* build_script from Home to movies-grid: through the rail to Movies. */
static bool to_the_grid(run *r)
{
    if (!expect(r, BS_BENCH_EXPECT_HOME, "the start"))
        return false;
    for (int i = 0; i < 40; i++)
        tap(r, BS_ACTION_LEFT);
    tap(r, BS_ACTION_DOWN);
    if (!expect(r, BS_BENCH_EXPECT_RAIL_MOVIES, "Select on the rail's Movies"))
        return false;
    tap(r, BS_ACTION_SELECT);
    pass(r, 2500);
    return expect(r, BS_BENCH_EXPECT_GRID, "before movies-grid");
}

/* The phase's moves at scale k. Returns the row focus was on when the Down
 * hold ended (the deepest the old script reached); r's min/max cover the
 * moves after it. */
static int grid_moves(run *r, const bs_bench_move *moves, size_t n, double k)
{
    int deepest = -1;
    for (size_t i = 0; i < n; i++) {
        const bs_bench_move *mv = &moves[i];
        if (mv->hold_ms > 0) {
            bs_core_on_held_action(r->core, "bench", mv->action, true);
            pass(r, (int64_t)(mv->hold_ms * k));
            bs_core_on_held_action(r->core, "bench", mv->action, false);
        } else {
            tap(r, mv->action);
        }
        if (i == 0) {
            deepest = focused_row(r);
            r->watching = true;
            r->min_row = r->max_row = deepest;
        }
        pass(r, mv->after_ms);
    }
    r->watching = false;
    return deepest;
}

/* fast-scroll's unmeasured steps and their checks: Right to the strip, up
 * to '#', Select, back at the grid's top. */
static bool to_fast_scroll(run *r)
{
    for (int i = 0; i < 8; i++) {
        tap(r, BS_ACTION_RIGHT);
        pass(r, 80);
    }
    for (int i = 0; i < 27; i++) {
        tap(r, BS_ACTION_UP);
        pass(r, 80);
    }
    if (!expect(r, BS_BENCH_EXPECT_STRIP_TOP, "Select on the letter strip's '#'"))
        return false;
    tap(r, BS_ACTION_SELECT);
    pass(r, 2000);
    return expect(r, BS_BENCH_EXPECT_GRID, "before fast-scroll");
}

/* The phase stays between the rows the Down hold reached and those the Up
 * hold came back to: nothing after the Down hold goes deeper, none reaches
 * the grid's first or last row, and fast-scroll's steps then start where
 * they expect (the hold Right ends on the letter strip). */
static void test_movies_grid_stays_within_the_rows_the_down_hold_reached(void)
{
    test_env *env = test_env_new();
    run r = {.env = env, .core = a_library(env)};
    int last_row = (MOVIES - 1) / COLS;
    if (to_the_grid(&r)) {
        int deepest = grid_moves(&r, bs_bench_grid_moves, bs_bench_grid_move_count, 1.0);
        CHECK(deepest > 20 && deepest < last_row); /* the hold ran its repeat, short of the end */
        CHECK_AT(r.max_row <= deepest, __FILE__, __LINE__, "focus went to row %d, past the Down hold's %d", r.max_row,
                 deepest);
        CHECK_AT(r.min_row > 0, __FILE__, __LINE__, "focus went back to the first row");
        CHECK(r.max_row < last_row);
        CHECK(!r.off_grid);
        const bs_screen_model *m = bs_core_model(r.core);
        const bs_model_section *s = m->focus.section >= 0 ? &m->sections[m->focus.section] : NULL;
        CHECK_AT(s && s->kind == BS_SECTION_LETTER_STRIP, __FILE__, __LINE__, "the hold Right didn't end on the strip");
        CHECK(to_fast_scroll(&r));
        printf("movies-grid: the Down hold reached row %d; after it, rows %d to %d of %d\n", deepest, r.min_row,
               r.max_row, last_row + 1);
    }
    test_env_free(env);
}

/* With batch 12's first and last Actions working, the taps the script had
 * after the Right hold jump to the grid's last and first posters: the span
 * the phase scrolls through becomes the whole grid. (Why they are gone.) */
static void test_the_old_end_and_home_taps_now_cross_the_whole_grid(void)
{
    bs_bench_move moves[16];
    size_t n = bs_bench_grid_move_count;
    memcpy(moves, bs_bench_grid_moves, n * sizeof *moves);
    moves[n - 1].after_ms = 700; /* the Right hold, then End and Home as the script had them */
    moves[n++] = (bs_bench_move){BS_ACTION_LAST, 0, 1500};
    moves[n++] = (bs_bench_move){BS_ACTION_FIRST, 0, 1500};
    test_env *env = test_env_new();
    run r = {.env = env, .core = a_library(env)};
    if (to_the_grid(&r)) {
        int deepest = grid_moves(&r, moves, n, 1.0);
        CHECK(r.max_row == (MOVIES - 1) / COLS && r.max_row > deepest);
        CHECK_INT(r.min_row, 0);
    }
    test_env_free(env);
}

/* The short mechanics run (k = 0.25): the closed-loop checks still hold. */
static void test_the_short_run_reaches_fast_scroll(void)
{
    test_env *env = test_env_new();
    run r = {.env = env, .core = a_library(env)};
    if (to_the_grid(&r)) {
        grid_moves(&r, bs_bench_grid_moves, bs_bench_grid_move_count, 0.25);
        CHECK(!r.off_grid);
        CHECK(to_fast_scroll(&r));
    }
    test_env_free(env);
}

int main(void)
{
    RUN(test_movies_grid_stays_within_the_rows_the_down_hold_reached);
    RUN(test_the_old_end_and_home_taps_now_cross_the_whole_grid);
    RUN(test_the_short_run_reaches_fast_scroll);
    return test_report();
}
