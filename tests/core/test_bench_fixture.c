/* The bench library (ticket 250): tools/bench-fixture.sh's Movies, as
 * tests/fixtures/serve_sources.py makes them, through the real core, have
 * the shape every headless --bench run relies on:
 *   - a Home row long enough for home-scroll (bs_bench_scroll_row: at least
 *     BS_BENCH_SCROLL_ROW_MIN cards), so the phase is never skipped;
 *   - a Movies grid as long as winbox's (fast-scroll showed 573 cards
 *     there, 571 on this one), so movies-grid's holds and fast-scroll's
 *     run measure a long grid.
 * Two of this week's alarms (the run that stopped at step 125, and the
 * home-fanart "regression") were runs on the 52-Movie default fixture.
 *
 *   test_bench_fixture <movies.json>
 *
 * meson makes movies.json with serve_sources.py --dump-movies and the
 * script's settings (--copies 11 --recent 13), its dates counted back from
 * the fake Clock's wall time. Series are left out: the Movies alone give
 * the row. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/tunables.h"
#include "harness.h"
#include "ui/bench_rules.h"

/* The grid shows the Movies with a file: 550 here, and fast-scroll then
 * shows 571 cards, as winbox's showed 573 (2026-11-13). */
#define MIN_MOVIES 540
#define RECENT 13      /* tools/bench-fixture.sh's --recent */

static const char *movies_json;

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(99);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = bs_xcalloc((size_t)n + 1, 1);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        perror(path);
        exit(99);
    }
    fclose(f);
    return buf;
}

static bs_core *the_bench_library(test_env *env)
{
    char *body = read_file(movies_json);
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200, body);
    free(body);
    fake_sonarr_serve(&env->http, NULL, 0);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* home-scroll finds its row: Recently Added Movies, RECENT cards. */
static void test_home_has_a_row_home_scroll_can_scroll(void)
{
    test_env *env = test_env_new();
    bs_core *core = the_bench_library(env);
    const bs_screen_model *m = bs_core_model(core);
    int row = bs_bench_scroll_row(m);
    size_t cards = row >= 0 ? m->sections[row].item_count : 0;
    fprintf(stderr, "  home-scroll's row: %d, %zu cards (at least %d needed)\n", row, cards, BS_BENCH_SCROLL_ROW_MIN);
    CHECK(row >= 0);
    CHECK(cards >= BS_BENCH_SCROLL_ROW_MIN);
    CHECK_INT((int)cards, RECENT);
    test_env_free(env);
}

/* The Movies grid is as long as winbox's. */
static void test_the_movies_grid_is_as_long_as_winboxs(void)
{
    test_env *env = test_env_new();
    bs_core *core = the_bench_library(env);
    test_open_section(core, BS_RAIL_MOVIES);
    const bs_screen_model *m = bs_core_model(core);
    size_t posters = 0;
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].item_count > posters)
            posters = m->sections[i].item_count;
    fprintf(stderr, "  the Movies grid: %zu posters (at least %d needed), %zu rows of %d\n", posters, MIN_MOVIES,
            (posters + BS_POSTER_GRID_COLUMNS - 1) / BS_POSTER_GRID_COLUMNS, BS_POSTER_GRID_COLUMNS);
    CHECK(posters >= MIN_MOVIES);
    test_env_free(env);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_bench_fixture <movies.json>\n");
        return 99;
    }
    movies_json = argv[1];
    RUN(test_home_has_a_row_home_scroll_can_scroll);
    RUN(test_the_movies_grid_is_as_long_as_winboxs);
    return test_report();
}
