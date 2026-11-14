/* The bench script's Movies grid steps against the real core: from Home
 * through the rail, movies-grid, fast-scroll's unmeasured preamble and its
 * letter jumps, back to a full row's first column, and pages, with the
 * bench's Actions, timings and the Input Mapper's repeat.
 *
 * Ticket 163: movies-grid's End and Home taps did nothing when the script
 * was written and on next20 (47e22c9); batch 12 (4ce3949) made them jump to
 * the grid's last and first posters, widening what the phase scrolled
 * through. They are gone from bs_bench_grid_moves.
 *
 * Ticket 191 (0.3.0-rc.1's headless bench, 52 Movies in 8 rows): without
 * them, the 3 s Up hold climbed past the top row into the sort/filter
 * header, and "Select on the letter strip's '#'" stopped the run. The Up
 * hold is now let go at the top row (bs_bench_held_done), the preamble
 * moves onto the strip closed-loop (bs_bench_to_strip_move), and the way
 * to pages goes to a full row's first column (bs_bench_to_column0_move).
 * These run on catalogs from 8 to 1000 Movies. */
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
#define COLS BS_POSTER_GRID_COLUMNS
#define POLL_MS 16 /* the loop polls the bench every pass: a frame apart while anything moves */

/* `n` Movies in A-Z order, titled across the alphabet ("A0000", ..., "Z0999"),
 * so the letter strip's jumps land on Movies; the last five arrived
 * recently, so Home has cards (the bench starts from Home). */
static bs_core *a_library(test_env *env, int n)
{
    fake_movie *movies = bs_xcalloc((size_t)n, sizeof *movies);
    char **titles = bs_xcalloc((size_t)n, sizeof *titles);
    static char recent[5][32];
    for (int i = 0; i < 5; i++) {
        time_t t = (time_t)((NOW - (int64_t)(i + 1) * DAY) / 1000);
        strftime(recent[i], sizeof recent[i], "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
    }
    for (int i = 0; i < n; i++) {
        titles[i] = bs_xasprintf("%c%04d", 'A' + i * 26 / n, i);
        movies[i] = (fake_movie){.tmdb = 1000 + i, .title = titles[i], .year = 2000, .file = "/m/x.mkv",
                                 .date_added = i >= n - 5 ? recent[n - 1 - i] : "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&env->http, movies, (size_t)n);
    for (int i = 0; i < n; i++)
        free(titles[i]);
    free(titles);
    free(movies);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* The script as it is, or as main's 0.3.0-rc.1 had it (the Up hold held
 * its full time, 8 Rights onto the strip, Lefts to the row's first column). */
typedef enum script { SCRIPT_NOW, SCRIPT_RC1 } script;

typedef struct run {
    test_env *env;
    bs_core *core;
    script sc;
    int guarded; /* the Action held to let go where bs_bench_held_done says; -1 none */
    bool in_grid_phase;
    bool header_in_phase; /* focus entered the header during movies-grid */
    int min_row, max_row; /* the grid rows focus was on after the Down hold */
    bool hitch_at_row1;   /* the loop hitches 400 ms once focus reaches row 1 in the guarded Up hold */
    bool hitched;
    bool after_down;
    char stopped[200]; /* the first check that failed, "" none */
} run;

static void watch(run *r)
{
    if (!r->in_grid_phase)
        return;
    const bs_screen_model *m = bs_core_model(r->core);
    const bs_model_section *s = m->focus.section >= 0 && (size_t)m->focus.section < m->section_count
                                    ? &m->sections[m->focus.section]
                                    : NULL;
    if (s && s->kind == BS_SECTION_BUTTONS)
        r->header_in_phase = true;
    if (r->after_down && s && s->kind == BS_SECTION_GRID && m->focus.item >= 0) {
        int row = m->focus.item / COLS;
        r->min_row = row < r->min_row ? row : r->min_row;
        r->max_row = row > r->max_row ? row : r->max_row;
    }
}

static void pass(run *r, int64_t ms)
{
    for (int64_t i = 0; i < ms; i++) {
        fake_clock_advance(&r->env->clock, 1);
        if (i % POLL_MS == 0 && r->guarded >= 0 && bs_bench_held_done(bs_core_model(r->core), (bs_action)r->guarded)) {
            bs_core_on_held_action(r->core, "bench", (bs_action)r->guarded, false);
            r->guarded = -1;
        }
        int64_t dl = bs_core_next_deadline_ms(r->core);
        if (dl >= 0 && r->env->clock.monotonic_ms >= dl)
            bs_core_tick(r->core);
        watch(r);
        if (r->hitch_at_row1 && !r->hitched && r->guarded == BS_ACTION_UP &&
            bs_core_model(r->core)->focus.item / COLS == 1) {
            /* A 400 ms frame (posters loading on the way up), then the
             * loop's next pass: the bench's poll, then the core's tick,
             * where the Input Mapper catches up on the repeats it missed
             * (3 at 8 Hz). */
            r->hitched = true;
            fake_clock_advance(&r->env->clock, 400);
            if (bs_bench_held_done(bs_core_model(r->core), BS_ACTION_UP)) {
                bs_core_on_held_action(r->core, "bench", BS_ACTION_UP, false);
                r->guarded = -1;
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

/* A closed-loop check: false stops the run, as bench.c's do. */
static bool expect(run *r, bs_bench_expect e, const char *what)
{
    char saw[160];
    if (r->stopped[0])
        return false;
    if (bs_bench_expect_check(bs_core_model(r->core), e, saw, sizeof saw))
        return true;
    snprintf(r->stopped, sizeof r->stopped, "%s: %s", what, saw);
    return false;
}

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

/* movies-grid: the moves of `moves` at scale k. Returns the row the Down
 * hold reached. */
static int grid_moves(run *r, const bs_bench_move *moves, size_t n, double k)
{
    int deepest = -1;
    r->in_grid_phase = true;
    for (size_t i = 0; i < n; i++) {
        const bs_bench_move *mv = &moves[i];
        if (mv->hold_ms > 0) {
            bool guard = mv->guarded && r->sc == SCRIPT_NOW;
            if (!guard) {
                bs_core_on_held_action(r->core, "bench", mv->action, true);
            } else if (!bs_bench_held_done(bs_core_model(r->core), mv->action)) {
                bs_core_on_held_action_watched(r->core, "bench", mv->action); /* as bench.c's S_HELD_GUARDED */
                r->guarded = (int)mv->action;
            }
            pass(r, (int64_t)(mv->hold_ms * k));
            if (r->guarded == (int)mv->action)
                r->guarded = -1;
            bs_core_on_held_action(r->core, "bench", mv->action, false);
        } else {
            tap(r, mv->action);
        }
        if (i == 0) {
            const bs_screen_model *m = bs_core_model(r->core);
            deepest = m->focus.item / COLS;
            r->after_down = true;
            r->min_row = r->max_row = deepest;
        }
        pass(r, mv->after_ms);
    }
    r->in_grid_phase = false;
    r->after_down = false;
    return deepest;
}

/* A closed-loop step as bench.c runs S_TO_STRIP and S_TO_COLUMN0. */
static void closed_loop(run *r, bool (*next)(const bs_screen_model *, bs_action *))
{
    bs_action a;
    for (int i = 0; i < 64 && next(bs_core_model(r->core), &a); i++)
        tap(r, a);
}

/* RC1's step to the row's first column: Lefts only. */
static void rc1_to_column0(run *r)
{
    const bs_screen_model *m = bs_core_model(r->core);
    int lefts = m->focus.item > 0 ? m->focus.item % COLS : 0;
    for (int i = 0; i < lefts; i++)
        tap(r, BS_ACTION_LEFT);
}

/* fast-scroll: the preamble onto the strip, '#', the Down hold, the two
 * letter jumps. */
static bool fast_scroll(run *r, double k)
{
    if (r->sc == SCRIPT_NOW) {
        closed_loop(r, bs_bench_to_strip_move);
        pass(r, 8 * 80);
    } else {
        for (int i = 0; i < 8; i++) {
            tap(r, BS_ACTION_RIGHT);
            pass(r, 80);
        }
    }
    for (int i = 0; i < 27; i++) {
        tap(r, BS_ACTION_UP);
        pass(r, 80);
    }
    if (!expect(r, BS_BENCH_EXPECT_STRIP_TOP, "Select on the letter strip's '#'"))
        return false;
    tap(r, BS_ACTION_SELECT);
    pass(r, 2000);
    if (!expect(r, BS_BENCH_EXPECT_GRID, "before fast-scroll"))
        return false;
    bs_core_on_held_action(r->core, "bench", BS_ACTION_DOWN, true);
    pass(r, (int64_t)(12000 * k));
    bs_core_on_held_action(r->core, "bench", BS_ACTION_DOWN, false);
    pass(r, 1500);
    for (int j = 0; j < 2; j++) {
        for (int i = 0; i < 7; i++) {
            tap(r, BS_ACTION_RIGHT);
            pass(r, 150);
        }
        pass(r, 300);
        for (int i = 0; i < 8; i++) {
            tap(r, BS_ACTION_UP);
            pass(r, 150);
        }
        pass(r, 300);
        if (!expect(r, BS_BENCH_EXPECT_STRIP, j ? "the second letter jump's Select" : "the first letter jump's Select"))
            return false;
        tap(r, BS_ACTION_SELECT);
        pass(r, 2000);
    }
    return expect(r, BS_BENCH_EXPECT_GRID, "after the letter jumps");
}

/* To a full row's first column, then pages' three Movies and return's
 * three (Play left out: the stand-in Player isn't here), each closed with
 * Back and followed by a Right, as the script does. */
static bool pages(run *r)
{
    if (r->sc == SCRIPT_NOW)
        closed_loop(r, bs_bench_to_column0_move);
    else
        rc1_to_column0(r);
    pass(r, 1000);
    for (int m = 0; m < 6; m++) {
        if (!expect(r, BS_BENCH_EXPECT_GRID, m < 3 ? "Select to open a Movie page (pages)" : "Select to open a Movie page (return)"))
            return false;
        tap(r, BS_ACTION_SELECT);
        pass(r, 1800);
        if (!expect(r, BS_BENCH_EXPECT_MOVIE_PAGE, "the Movie page opened"))
            return false;
        if (m < 3) {
            tap(r, BS_ACTION_MENU);
            pass(r, 900);
            if (!expect(r, BS_BENCH_EXPECT_MENU, "the Menu opened (pages)"))
                return false;
            tap(r, BS_ACTION_BACK);
            pass(r, 700);
        }
        tap(r, BS_ACTION_BACK);
        pass(r, 900);
        if (!expect(r, BS_BENCH_EXPECT_GRID, "the Movie page closed"))
            return false;
        tap(r, BS_ACTION_RIGHT);
        pass(r, 700);
    }
    return expect(r, BS_BENCH_EXPECT_GRID, "before return's end");
}

typedef struct outcome {
    bool reached_end;
    bool header_in_phase;
    int deepest, min_row, max_row;
    char stopped[200];
} outcome;

static outcome run_script_hitched(int movies, script sc, double k, bool hitch, bool *hitched)
{
    test_env *env = test_env_new();
    run r = {.env = env, .core = a_library(env, movies), .sc = sc, .guarded = -1, .hitch_at_row1 = hitch};
    outcome o = {0};
    if (to_the_grid(&r)) {
        o.deepest = grid_moves(&r, bs_bench_grid_moves, bs_bench_grid_move_count, k);
        o.reached_end = fast_scroll(&r, k) && pages(&r);
    }
    o.header_in_phase = r.header_in_phase;
    o.min_row = r.min_row;
    o.max_row = r.max_row;
    snprintf(o.stopped, sizeof o.stopped, "%s", r.stopped);
    if (hitched)
        *hitched = r.hitched;
    test_env_free(env);
    return o;
}

static outcome run_script(int movies, script sc, double k) { return run_script_hitched(movies, sc, k, false, NULL); }

/* On every catalog size, full and short last rows, at full and short-run
 * scale: the script runs from Home through pages without stopping, and
 * focus never enters the header during movies-grid. On a grid taller than
 * the Down hold reaches, nothing after it goes deeper (ticket 163). */
static void test_the_grid_steps_run_on_any_catalog_size(void)
{
    static const int sizes[] = {8, 14, 30, 49, 52, 100, 1000};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++)
        for (int short_run = 0; short_run < 2; short_run++) {
            double k = short_run ? 0.25 : 1.0;
            outcome o = run_script(sizes[i], SCRIPT_NOW, k);
            CHECK_AT(o.reached_end, __FILE__, __LINE__, "%d Movies, k %.2f: stopped at %s", sizes[i], k, o.stopped);
            CHECK_AT(!o.header_in_phase, __FILE__, __LINE__, "%d Movies, k %.2f: focus entered the header in movies-grid",
                     sizes[i], k);
            int last_row = (sizes[i] - 1) / COLS;
            if (!short_run && o.deepest < last_row) {
                CHECK_AT(o.max_row <= o.deepest, __FILE__, __LINE__, "%d Movies: row %d, past the Down hold's %d",
                         sizes[i], o.max_row, o.deepest);
                CHECK_AT(o.min_row > 0, __FILE__, __LINE__, "%d Movies: back to the first row", sizes[i]);
            }
            if (!short_run)
                printf("%d Movies: the Down hold reached row %d of %d; after it rows %d to %d\n", sizes[i], o.deepest,
                       last_row + 1, o.min_row, o.max_row);
        }
}

/* Ticket 235: the loop hitches for 400 ms just as the guarded Up hold
 * reaches row 1. The next tick's catch-up repeats must not carry focus
 * past the top row into the header before the bench's next poll. */
static void test_a_hitch_at_row_1_does_not_carry_the_up_hold_into_the_header(void)
{
    bool hitched = false;
    outcome o = run_script_hitched(52, SCRIPT_NOW, 1.0, true, &hitched);
    CHECK(hitched);
    CHECK(o.reached_end);
    CHECK(!o.header_in_phase);
}

/* The dev box's 52 Movies with main's 0.3.0-rc.1 script: the Up hold
 * enters the header and the run stops before Select on '#'. */
static void test_rc1s_script_stopped_on_52_movies(void)
{
    outcome o = run_script(52, SCRIPT_RC1, 1.0);
    CHECK(!o.reached_end);
    CHECK(o.header_in_phase);
    CHECK(strncmp(o.stopped, "Select on the letter strip's '#'", 32) == 0);
    printf("rc1 on 52 Movies: stopped at %s\n", o.stopped);
}

/* With batch 12's first and last Actions working, the taps the script had
 * after the Right hold jump to the grid's last and first posters: the span
 * the phase scrolls through becomes the whole grid (ticket 163). */
static void test_the_old_end_and_home_taps_now_cross_the_whole_grid(void)
{
    bs_bench_move moves[16];
    size_t n = bs_bench_grid_move_count;
    memcpy(moves, bs_bench_grid_moves, n * sizeof *moves);
    moves[n - 1].after_ms = 700;
    moves[n++] = (bs_bench_move){BS_ACTION_LAST, 0, 1500, false};
    moves[n++] = (bs_bench_move){BS_ACTION_FIRST, 0, 1500, false};
    test_env *env = test_env_new();
    run r = {.env = env, .core = a_library(env, 1000), .guarded = -1};
    if (to_the_grid(&r)) {
        int deepest = grid_moves(&r, moves, n, 1.0);
        CHECK(r.max_row == 999 / COLS && r.max_row > deepest);
        CHECK_INT(r.min_row, 0);
    }
    test_env_free(env);
}

int main(void)
{
    RUN(test_the_grid_steps_run_on_any_catalog_size);
    RUN(test_a_hitch_at_row_1_does_not_carry_the_up_hold_into_the_header);
    RUN(test_rc1s_script_stopped_on_52_movies);
    RUN(test_the_old_end_and_home_taps_now_cross_the_whole_grid);
    return test_report();
}
