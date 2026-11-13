/* The Movies and Series grids' sort, Unwatched filter and letter strip
 * (ticket 19), driven through Actions and read from the Screen Model. */
#include <stdlib.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/screens/poster_grid.h"
#include "core/screens/screen.h"
#include "core/tunables.h"
#include "harness.h"
#include "series_helpers.h"

#define COLS BS_POSTER_GRID_COLUMNS
#define HINT "Sort and filter (header above the grid)"

/* ---- Helpers ------------------------------------------------------------------ */

static void press_n(bs_core *core, bs_action action, int n)
{
    for (int i = 0; i < n; i++)
        press(core, action);
}

/* The grid's Titles in order, " | " between. */
static const char *titles(bs_core *core)
{
    static char out[1024];
    out[0] = 0;
    const bs_model_section *g = grid(core);
    for (size_t i = 0; g && i < g->item_count; i++) {
        if (i)
            strcat(out, " | ");
        strcat(out, g->items[i].lines[0]);
    }
    return out;
}

static const bs_model_section *header(bs_core *core)
{
    return bs_model_find_section(model(core), BS_SECTION_BUTTONS);
}

static const bs_model_section *strip(bs_core *core)
{
    return bs_model_find_section(model(core), BS_SECTION_LETTER_STRIP);
}

static const char *sort_label(bs_core *core) { return header(core) ? header(core)->items[0].lines[1] : NULL; }

static const char *focused_title(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(model(core));
    return item && item->card == BS_CARD_POSTER ? item->lines[0] : NULL;
}

static bool focus_in_header(bs_core *core)
{
    const bs_screen_model *m = model(core);
    return header(core) && m->focus.section >= 0 && &m->sections[m->focus.section] == header(core);
}

static bool focus_on_strip(bs_core *core)
{
    const bs_screen_model *m = model(core);
    return strip(core) && m->focus.section >= 0 && &m->sections[m->focus.section] == strip(core);
}

/* From a poster in the top row: Up to the header, Select on Sort `n` times. */
static void sort_cycle(bs_core *core, int n)
{
    if (!focus_in_header(core))
        press(core, BS_ACTION_UP);
    while (model(core)->focus.item != BS_GRID_HEADER_SORT)
        press(core, BS_ACTION_LEFT);
    press_n(core, BS_ACTION_SELECT, n);
}

static void toggle_unwatched(bs_core *core)
{
    if (!focus_in_header(core))
        press(core, BS_ACTION_UP);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT);
}

static void back_to_grid(bs_core *core) { press(core, BS_ACTION_DOWN); }

static bs_core *start_movies(test_env *env, const fake_movie *movies, size_t count)
{
    fake_radarr_serve_movies(&env->http, movies, count);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static bs_core *restart_core(test_env *env)
{
    test_env_stop(env);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

#define ADDED(m) "2026-" m "T00:00:00Z"

static const fake_movie four_movies[] = {
    {.tmdb = 1, .title = "Alpha", .year = 2001, .rating = 5.0, .file = "/m/a.mkv", .date_added = ADDED("01-01")},
    {.tmdb = 2, .title = "Bravo", .year = 1999, .rating = 9.0, .file = "/m/b.mkv", .date_added = ADDED("03-01")},
    {.tmdb = 3, .title = "Charlie", .year = 2010, .file = "/m/c.mkv", .date_added = ADDED("02-01")},
    {.tmdb = 4, .title = "Delta", .year = 2010, .rating = 7.0, .file = "/m/d.mkv", .date_added = ADDED("01-15")},
};

/* ---- Sort orders: Movies --------------------------------------------------------- */

static void test_movies_sort_a_to_z_by_default_with_a_header(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    CHECK_STR(titles(core), "Alpha | Bravo | Charlie | Delta");
    CHECK(header(core) != NULL);
    CHECK_STR(header(core)->items[0].lines[0], "Sort");
    CHECK_STR(sort_label(core), "A–Z");
    CHECK_STR(header(core)->items[1].lines[0], "Unwatched only");
    CHECK_STR(header(core)->items[1].lines[1], "Off");
    CHECK(strip(core) != NULL);
    test_env_free(env);
}

static void test_movies_sort_by_recently_added_year_and_rating(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    sort_cycle(core, 1);
    CHECK_STR(sort_label(core), "Recently Added");
    CHECK_STR(titles(core), "Bravo | Charlie | Delta | Alpha"); /* newest Arrival first */
    sort_cycle(core, 1);
    CHECK_STR(sort_label(core), "Year");
    CHECK_STR(titles(core), "Charlie | Delta | Alpha | Bravo"); /* newest first, ties A–Z */
    sort_cycle(core, 1);
    CHECK_STR(sort_label(core), "Rating");
    CHECK_STR(titles(core), "Bravo | Delta | Alpha | Charlie"); /* highest first, unrated last */
    sort_cycle(core, 1);
    CHECK_STR(sort_label(core), "A–Z"); /* round again */
    CHECK_STR(titles(core), "Alpha | Bravo | Charlie | Delta");
    test_env_free(env);
}

static void test_the_letter_strip_is_only_for_a_to_z(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    CHECK(strip(core) != NULL);
    sort_cycle(core, 1);
    CHECK(strip(core) == NULL);
    press(core, BS_ACTION_DOWN);
    press_n(core, BS_ACTION_RIGHT, 6); /* the right edge: no strip to enter */
    CHECK(!focus_on_strip(core));
    CHECK(focused_title(core) != NULL);
    test_env_free(env);
}

/* ---- Sort orders: Series ----------------------------------------------------------- */

#define EP(season, n, tvdb, file, added) {season, n, tvdb, NULL, "2025-01-01T00:00:00Z", file, added, 0}

static const fake_episode eps_a[] = {EP(1, 1, 1101, 11, "2026-01-01T00:00:00Z"), EP(1, 2, 1102, 12, "2026-01-02T00:00:00Z")};
static const fake_episode eps_b[] = {EP(1, 1, 2101, 21, "2026-01-01T00:00:00Z"), EP(1, 2, 2102, 22, "2026-04-01T00:00:00Z")};
static const fake_episode eps_c[] = {EP(1, 1, 3101, 31, "2026-02-01T00:00:00Z")};
static const fake_episode eps_d[] = {EP(1, 1, 4101, 0, NULL)}; /* no file: not in the Library */

static const fake_series four_series[] = {
    {.tvdb = 1, .title = "Alpha Show", .year = 2005, .rating = 6.0, .episodes = eps_a, .episode_count = 2},
    {.tvdb = 2, .title = "Bravo Show", .year = 2020, .rating = 9.5, .episodes = eps_b, .episode_count = 2},
    {.tvdb = 3, .title = "Charlie Show", .year = 2020, .rating = 8.0, .episodes = eps_c, .episode_count = 1},
    {.tvdb = 4, .title = "Delta Show", .year = 2030, .episodes = eps_d, .episode_count = 1},
};

static void test_series_sort_in_every_order(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, four_series, 4);
    open_series_grid(core);
    CHECK_STR(titles(core), "Alpha Show | Bravo Show | Charlie Show");
    sort_cycle(core, 1);
    CHECK_STR(titles(core), "Bravo Show | Charlie Show | Alpha Show"); /* newest Episode Arrival */
    sort_cycle(core, 1);
    CHECK_STR(titles(core), "Bravo Show | Charlie Show | Alpha Show"); /* 2020, 2020 (A–Z), 2005 */
    sort_cycle(core, 1);
    CHECK_STR(sort_label(core), "Rating");
    CHECK_STR(titles(core), "Bravo Show | Charlie Show | Alpha Show");
    test_env_free(env);
}

static void test_series_year_and_rating_are_not_just_the_recent_order(void)
{
    test_env *env = test_env_new();
    fake_series s[] = {
        {.tvdb = 1, .title = "Alpha", .year = 2024, .rating = 7.0, .episodes = eps_a, .episode_count = 2},
        {.tvdb = 2, .title = "Bravo", .year = 1990, .rating = 5.0, .episodes = eps_b, .episode_count = 2},
        {.tvdb = 3, .title = "Charlie", .year = 2010, .rating = 9.0, .episodes = eps_c, .episode_count = 1},
    };
    bs_core *core = start_with_series(env, s, 3);
    open_series_grid(core);
    sort_cycle(core, 1);
    CHECK_STR(titles(core), "Bravo | Charlie | Alpha"); /* by newest Episode Arrival: Apr, Feb, Jan */
    sort_cycle(core, 1);
    CHECK_STR(titles(core), "Alpha | Charlie | Bravo"); /* 2024, 2010, 1990 */
    sort_cycle(core, 1);
    CHECK_STR(titles(core), "Charlie | Alpha | Bravo"); /* 9, 7, 5 */
    test_env_free(env);
}

/* ---- The Unwatched filter ----------------------------------------------------------- */

static void test_the_unwatched_filter_hides_watched_movies(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    bs_core_mark_watched(core, "tmdb:2", true);
    CHECK_STR(titles(core), "Alpha | Bravo | Charlie | Delta"); /* the filter is off */
    toggle_unwatched(core);
    CHECK_STR(titles(core), "Alpha | Charlie | Delta");
    CHECK(header(core)->items[1].selected);
    CHECK_STR(header(core)->items[1].lines[1], "On");
    toggle_unwatched(core);
    CHECK_STR(titles(core), "Alpha | Bravo | Charlie | Delta");
    test_env_free(env);
}

static void test_the_unwatched_filter_hides_fully_watched_series_only(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, four_series, 4);
    bs_core_mark_episode_watched(core, "tvdb:1:ep:1101", true);
    bs_core_mark_episode_watched(core, "tvdb:2:ep:2101", true);
    bs_core_mark_episode_watched(core, "tvdb:2:ep:2102", true);
    open_series_grid(core);
    toggle_unwatched(core);
    CHECK_STR(titles(core), "Alpha Show | Charlie Show"); /* Alpha is half watched; Bravo is done */
    test_env_free(env);
}

static void test_a_filter_that_leaves_nothing_says_so_and_menu_turns_it_off(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 2);
    bs_core_mark_watched(core, "tmdb:1", true);
    bs_core_mark_watched(core, "tmdb:2", true);
    toggle_unwatched(core);
    CHECK_INT(grid(core)->item_count, 0);
    CHECK_STR(grid(core)->empty_text, "You've watched every Movie here");
    CHECK_CONTAINS(grid(core)->empty_hint, "Menu");
    CHECK(header(core) != NULL); /* the way back stays */
    CHECK(focus_in_header(core));
    CHECK(strip(core) == NULL);
    press(core, BS_ACTION_MENU);
    CHECK_STR(titles(core), "Alpha | Bravo");
    CHECK(grid(core)->empty_hint == NULL);
    test_env_free(env);
}

/* CS-13: on an empty filtered grid, header focus on Sort stays on Sort
 * through a Sort press and a reload. */
static void test_an_empty_filtered_grid_keeps_focus_on_sort_through_a_reload(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 2);
    bs_core_mark_watched(core, "tmdb:1", true);
    bs_core_mark_watched(core, "tmdb:2", true);
    toggle_unwatched(core);
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_UNWATCHED);
    press(core, BS_ACTION_LEFT);
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_SORT);
    press(core, BS_ACTION_SELECT); /* the sort changes */
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_SORT);
    bs_core_data_changed(core, BS_CHANGE_TITLES); /* a background sync */
    CHECK(focus_in_header(core));
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_SORT);
    test_env_free(env);
}

static void test_the_series_grid_says_every_series(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, four_series, 4);
    bs_core_mark_episode_watched(core, "tvdb:3:ep:3101", true);
    bs_core_mark_episode_watched(core, "tvdb:1:ep:1101", true);
    bs_core_mark_episode_watched(core, "tvdb:1:ep:1102", true);
    bs_core_mark_episode_watched(core, "tvdb:2:ep:2101", true);
    bs_core_mark_episode_watched(core, "tvdb:2:ep:2102", true);
    open_series_grid(core);
    toggle_unwatched(core);
    CHECK_STR(grid(core)->empty_text, "You've watched every Series here");
    test_env_free(env);
}

/* ---- Remembered across restarts ----------------------------------------------------------- */

static void test_sort_and_filter_survive_a_restart_separately_per_grid(void)
{
    test_env *env = test_env_new();
    fake_radarr_serve_movies(&env->http, four_movies, 4);
    bs_core *core = start_with_series(env, four_series, 4);
    bs_core_mark_watched(core, "tmdb:1", true);
    sort_cycle(core, 3); /* Rating */
    toggle_unwatched(core);
    CHECK_STR(titles(core), "Bravo | Delta | Charlie");
    open_series_grid(core);
    CHECK_STR(sort_label(core), "A–Z"); /* Series has its own */
    CHECK(!header(core)->items[1].selected);

    core = restart_core(env);
    CHECK_STR(sort_label(core), "Rating");
    CHECK(header(core)->items[1].selected);
    CHECK_STR(titles(core), "Bravo | Delta | Charlie");
    open_series_grid(core);
    CHECK_STR(sort_label(core), "A–Z");
    CHECK_STR(titles(core), "Alpha Show | Bravo Show | Charlie Show");
    test_env_free(env);
}

/* ---- What --bench reads (ticket 85) ------------------------------------------------------------ */

static void test_the_bench_reads_each_grids_saved_sort_and_filter(void)
{
    test_env *env = test_env_new();
    fake_radarr_serve_movies(&env->http, four_movies, 4);
    bs_core *core = start_with_series(env, four_series, 4);
    bool az = false, unwatched = true;
    const char *label = NULL;
    CHECK(bs_core_grid_saved(core, "movies", &az, &label, &unwatched));
    CHECK(az && !unwatched);
    CHECK_STR(label, "A–Z");
    sort_cycle(core, 1);
    toggle_unwatched(core);
    CHECK(bs_core_grid_saved(core, "movies", &az, &label, &unwatched));
    CHECK(!az && unwatched);
    CHECK_STR(label, "Recently Added");
    CHECK(bs_core_grid_saved(core, "series", &az, &label, &unwatched)); /* its own */
    CHECK(az && !unwatched);
    test_env_free(env);
}

static void test_household_writes_count_the_householders_state_not_a_syncs(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4); /* the sync wrote its sightings to state.db */
    CHECK_INT(bs_core_household_writes(core), 0);
    sort_cycle(core, 1);
    uint64_t after_sort = bs_core_household_writes(core);
    CHECK(after_sort > 0);
    bs_core_mark_watched(core, "tmdb:1", true);
    CHECK(bs_core_household_writes(core) > after_sort);
    test_env_free(env);
}

/* ---- Focus across changes ------------------------------------------------------------------- */

static void test_focus_stays_on_the_same_title_across_a_sort_change(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    press_n(core, BS_ACTION_RIGHT, 3);
    CHECK_STR(focused_title(core), "Delta");
    sort_cycle(core, 1); /* Recently Added: Delta is third now */
    back_to_grid(core);
    CHECK_STR(focused_title(core), "Delta");
    CHECK_INT(model(core)->focus.item, 2);
    test_env_free(env);
}

static void test_focus_goes_to_the_nearest_index_when_the_title_drops_out(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    bs_core_mark_watched(core, "tmdb:3", true);
    press_n(core, BS_ACTION_RIGHT, 2);
    CHECK_STR(focused_title(core), "Charlie");
    toggle_unwatched(core);
    back_to_grid(core);
    CHECK_STR(focused_title(core), "Delta"); /* index 2 of Alpha | Bravo | Delta */
    press_n(core, BS_ACTION_RIGHT, 1);       /* off the end: the strip */
    press(core, BS_ACTION_LEFT);
    toggle_unwatched(core);
    back_to_grid(core);
    CHECK_STR(focused_title(core), "Delta");
    test_env_free(env);
}

/* ---- Header navigation ---------------------------------------------------------------------- */

static void test_up_from_the_top_row_reaches_the_header_and_down_comes_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_UP);
    CHECK(focus_in_header(core));
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_SORT);
    press(core, BS_ACTION_UP); /* nothing above */
    CHECK(focus_in_header(core));
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_UNWATCHED);
    press(core, BS_ACTION_RIGHT); /* no wrap */
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_UNWATCHED);
    press_n(core, BS_ACTION_LEFT, 2);
    CHECK(model(core)->rail.focused); /* Left from Sort goes on to the rail */
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_title(core), "Bravo");
    test_env_free(env);
}

static void test_menu_on_a_poster_offers_the_sort_and_filter_hint(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    press(core, BS_ACTION_MENU);
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK(entries != NULL);
    CHECK_STR(entries->items[entries->item_count - 1].lines[0], HINT);
    press_n(core, BS_ACTION_DOWN, 5);
    press(core, BS_ACTION_SELECT);
    CHECK(!model(core)->overlay.active);
    CHECK(focus_in_header(core));
    test_env_free(env);
}

/* X-5: the hint only moves focus; no data changed, so nothing reloads. */
static void test_the_sort_and_filter_hint_reloads_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, four_movies, 4);
    press(core, BS_ACTION_MENU);
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK(entries != NULL);
    press_n(core, BS_ACTION_DOWN, entries ? (int)entries->item_count - 1 : 0);
    uint64_t reloads = bs_core_reload_count(core);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(bs_core_reload_count(core), reloads);
    CHECK(!model(core)->overlay.active);
    CHECK(focus_in_header(core));
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_SORT);
    test_env_free(env);
}

static void test_menu_on_a_series_poster_offers_the_hint_too(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, four_series, 4);
    open_series_grid(core);
    press(core, BS_ACTION_MENU);
    CHECK(model(core)->overlay.active);
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK(entries != NULL);
    CHECK_STR(entries->items[entries->item_count - 1].lines[0], HINT);
    press_n(core, BS_ACTION_DOWN, (int)entries->item_count - 1);
    press(core, BS_ACTION_SELECT);
    CHECK(focus_in_header(core));
    test_env_free(env);
}

/* ---- The letter strip ------------------------------------------------------------------------- */

static const fake_movie lettered[] = {
    {.tmdb = 1, .title = "1917", .file = "/m/1.mkv", .date_added = ADDED("01-01")},
    {.tmdb = 2, .title = "Alien", .file = "/m/2.mkv", .date_added = ADDED("01-01")},
    {.tmdb = 3, .title = "Blade", .file = "/m/3.mkv", .date_added = ADDED("01-01")},
    {.tmdb = 4, .title = "Dune", .file = "/m/4.mkv", .date_added = ADDED("01-01")},
    {.tmdb = 5, .title = "Zodiac", .file = "/m/5.mkv", .date_added = ADDED("01-01")},
};

static const bs_model_item *strip_letter(bs_core *core, char letter)
{
    const bs_model_section *s = strip(core);
    for (size_t i = 0; s && i < s->item_count; i++)
        if (s->items[i].lines[0][0] == letter)
            return &s->items[i];
    return NULL;
}

static void test_the_strip_lists_every_letter_and_marks_the_empty_ones(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, lettered, 5);
    CHECK_INT(strip(core)->item_count, 27);
    CHECK_STR(strip(core)->items[0].lines[0], "#");
    CHECK_STR(strip(core)->items[26].lines[0], "Z");
    CHECK(!strip_letter(core, '#')->disabled && !strip_letter(core, 'A')->disabled);
    CHECK(strip_letter(core, 'C')->disabled);
    CHECK(strip_letter(core, 'Q')->disabled);
    CHECK(strip_letter(core, '#')->selected); /* the focused poster is 1917 */
    test_env_free(env);
}

static void test_right_from_the_last_column_enters_the_strip_and_ok_jumps_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, lettered, 5);
    press_n(core, BS_ACTION_RIGHT, 5); /* 4 moves along the row, then into the strip */
    CHECK(focus_on_strip(core));
    CHECK_INT(model(core)->focus.item, 26); /* at the letter of the focused poster, Zodiac */
    press_n(core, BS_ACTION_UP, 24);        /* B */
    CHECK_INT(model(core)->focus.item, 2);
    press(core, BS_ACTION_SELECT);
    CHECK(!focus_on_strip(core));
    CHECK_STR(focused_title(core), "Blade");
    test_env_free(env);
}

static void test_a_letter_with_no_titles_jumps_to_the_next_letter_that_has_one(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, lettered, 5);
    press_n(core, BS_ACTION_RIGHT, 5);
    press_n(core, BS_ACTION_UP, 23); /* C */
    CHECK(strip_letter(core, 'C')->disabled);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(focused_title(core), "Dune");
    test_env_free(env);
}

static void test_a_letter_past_the_last_title_jumps_to_the_last_letter_that_has_one(void)
{
    test_env *env = test_env_new();
    fake_movie m[] = {
        {.tmdb = 1, .title = "Alien", .file = "/m/1.mkv", .date_added = ADDED("01-01")},
        {.tmdb = 2, .title = "Dune", .file = "/m/2.mkv", .date_added = ADDED("01-01")},
    };
    bs_core *core = start_movies(env, m, 2);
    press_n(core, BS_ACTION_RIGHT, 2);
    CHECK(focus_on_strip(core));
    press_n(core, BS_ACTION_DOWN, 22); /* Z, from D */
    CHECK_INT(model(core)->focus.item, 26);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(focused_title(core), "Dune");
    test_env_free(env);
}

static void test_left_and_back_leave_the_strip_without_jumping(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, lettered, 5);
    press_n(core, BS_ACTION_RIGHT, 5);
    press_n(core, BS_ACTION_UP, 4);
    press(core, BS_ACTION_LEFT);
    CHECK_STR(focused_title(core), "Zodiac"); /* stayed where it was (the last poster) */
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_BACK);
    CHECK(!focus_on_strip(core));
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

/* first / last from the header or the strip land in the grid (CS-4, batch 12 answer 5). */
static void test_first_and_last_from_the_header_or_the_strip_land_in_the_grid(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, lettered, 5);
    press(core, BS_ACTION_UP);
    CHECK(focus_in_header(core));
    press(core, BS_ACTION_LAST);
    CHECK(!focus_in_header(core));
    CHECK_STR(focused_title(core), "Zodiac");
    press(core, BS_ACTION_UP);
    CHECK(focus_in_header(core));
    press(core, BS_ACTION_FIRST);
    CHECK_STR(focused_title(core), "1917");
    press_n(core, BS_ACTION_RIGHT, 5); /* along the row, then into the strip */
    CHECK(focus_on_strip(core));
    press(core, BS_ACTION_FIRST);
    CHECK(!focus_on_strip(core));
    CHECK_STR(focused_title(core), "1917");
    press_n(core, BS_ACTION_RIGHT, 5);
    CHECK(focus_on_strip(core));
    press(core, BS_ACTION_LAST); /* Zodiac is focused behind the strip: still to the grid */
    CHECK(!focus_on_strip(core));
    CHECK_STR(focused_title(core), "Zodiac");
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

static void test_the_letter_step_api_moves_between_letters_that_have_titles(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_movies(env, lettered, 5);
    bs_screen *screen = (bs_screen *)bs_core_content_screen(core);
    CHECK(bs_poster_grid_letter_step(screen, 1));
    bs_core_model_changed(core); /* rebuild the model, as the Action path will */
    CHECK_STR(focused_title(core), "Alien");
    CHECK(bs_poster_grid_letter_step(screen, 1));
    CHECK(bs_poster_grid_letter_step(screen, 1)); /* B, then C is empty: D */
    bs_core_model_changed(core);
    CHECK_STR(focused_title(core), "Dune");
    CHECK(bs_poster_grid_letter_step(screen, -1));
    bs_core_model_changed(core);
    CHECK_STR(focused_title(core), "Blade");
    CHECK(bs_poster_grid_letter_step(screen, 1));
    CHECK(bs_poster_grid_letter_step(screen, 1));
    CHECK(!bs_poster_grid_letter_step(screen, 1)); /* Zodiac is the last letter */
    bs_core_model_changed(core);
    CHECK_STR(focused_title(core), "Zodiac");
    sort_cycle(core, 1);
    CHECK(!bs_poster_grid_letter_step(screen, -1)); /* only for A–Z */
    test_env_free(env);
}

/* ---- One grid screen (CS-7) ------------------------------------------------------------------ */

#define SAME_COUNT (2 * COLS + 3) /* three rows, the last one short */

/* The same walk on whichever grid is on screen, with SAME_COUNT Titles
 * named "<prefix> 01".."<prefix> NN" in A–Z order. */
static void walk_the_grid(bs_core *core, const char *prefix)
{
    char want[32];
    CHECK_INT(model(core)->focus.item, 0);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(model(core)->focus.item, 1);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(model(core)->focus.item, 1 + COLS);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(model(core)->focus.item, 1 + 2 * COLS);
    press(core, BS_ACTION_DOWN); /* the bottom edge */
    CHECK_INT(model(core)->focus.item, 1 + 2 * COLS);
    press(core, BS_ACTION_LEFT);
    CHECK_INT(model(core)->focus.item, 2 * COLS);
    press(core, BS_ACTION_UP);
    CHECK_INT(model(core)->focus.item, COLS);
    snprintf(want, sizeof want, "%s %02d", prefix, COLS + 1);
    CHECK_STR(focused_title(core), want);
    /* Page keys: BS_GRID_PAGE_ROWS rows in the same column, stopping at the ends. */
    press(core, BS_ACTION_PAGE_UP);
    CHECK_INT(model(core)->focus.item, 0);
    press(core, BS_ACTION_PAGE_DOWN);
    CHECK_INT(model(core)->focus.item, 2 * COLS);
    press(core, BS_ACTION_PAGE_DOWN);
    CHECK_INT(model(core)->focus.item, 2 * COLS);
    press(core, BS_ACTION_PAGE_UP);
    CHECK_INT(model(core)->focus.item, 0);
    /* The mouse: the header, a letter, a poster; nothing out of range. */
    int header_s = header(core) ? (int)(header(core) - model(core)->sections) : -1;
    int strip_s = strip(core) ? (int)(strip(core) - model(core)->sections) : -1;
    int grid_s = grid(core) ? (int)(grid(core) - model(core)->sections) : -1;
    CHECK(bs_core_focus(core, &(bs_pointer_target){.section = header_s, .item = BS_GRID_HEADER_UNWATCHED}));
    CHECK(focus_in_header(core));
    CHECK_INT(model(core)->focus.item, BS_GRID_HEADER_UNWATCHED);
    CHECK(bs_core_focus(core, &(bs_pointer_target){.section = strip_s, .item = 3}));
    CHECK(focus_on_strip(core));
    CHECK_INT(model(core)->focus.item, 3);
    CHECK(bs_core_focus(core, &(bs_pointer_target){.section = grid_s, .item = COLS + 2}));
    CHECK_INT(model(core)->focus.section, grid_s);
    CHECK_INT(model(core)->focus.item, COLS + 2);
    CHECK(!bs_core_focus(core, &(bs_pointer_target){.section = grid_s, .item = SAME_COUNT}));
    CHECK_INT(model(core)->focus.item, COLS + 2);
    snprintf(want, sizeof want, "%s %02d", prefix, COLS + 3);
    CHECK_STR(focused_title(core), want);
}

static void test_the_series_grid_moves_and_opens_like_the_movies_grid(void)
{
    static char names[3][SAME_COUNT][24];
    fake_movie movies[SAME_COUNT];
    fake_series series[SAME_COUNT];
    fake_episode eps[SAME_COUNT][1];
    for (int i = 0; i < SAME_COUNT; i++) {
        snprintf(names[0][i], sizeof names[0][i], "Film %02d", i + 1);
        snprintf(names[1][i], sizeof names[1][i], "Show %02d", i + 1);
        snprintf(names[2][i], sizeof names[2][i], "/m/%02d.mkv", i + 1);
        movies[i] = (fake_movie){.tmdb = i + 1, .title = names[0][i], .file = names[2][i], .date_added = ADDED("01-01")};
        eps[i][0] = (fake_episode)EP(1, 1, 9000 + i, 100 + i, "2026-01-01T00:00:00Z");
        series[i] = (fake_series){.tvdb = i + 1, .title = names[1][i], .episodes = eps[i], .episode_count = 1};
    }

    test_env *env = test_env_new();
    bs_core *core = start_movies(env, movies, SAME_COUNT);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    walk_the_grid(core, "Film");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(bs_model_top(model(core))->subject.key, "tmdb:10");
    test_env_free(env);

    env = test_env_new();
    core = start_with_series(env, series, SAME_COUNT);
    open_series_grid(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_grid);
    CHECK_STR(grid(core)->title, "Series");
    walk_the_grid(core, "Show");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(bs_model_top(model(core))->subject.key, "tvdb:10");
    press(core, BS_ACTION_BACK); /* back on the same poster */
    CHECK_INT(top_kind(core), BS_SCREEN_series_grid);
    CHECK_STR(focused_title(core), "Show 10");
    test_env_free(env);
}

static void test_letter_jump_index_is_pure_and_total(void)
{
    const char l[] = {'#', 'A', 'A', 'D', 'Z'};
    CHECK_INT(bs_letter_jump_index(l, 5, bs_letter_slot('A')), 1);
    CHECK_INT(bs_letter_jump_index(l, 5, bs_letter_slot('B')), 3);
    CHECK_INT(bs_letter_jump_index(l, 5, bs_letter_slot('E')), 4);
    CHECK_INT(bs_letter_jump_index(l, 4, bs_letter_slot('Q')), 3);
    CHECK_INT(bs_letter_jump_index(l, 0, 0), -1);
    CHECK_INT(bs_letter_slot('#'), 0);
    CHECK_INT(bs_letter_slot('Z'), 26);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests start on Movies */
    RUN(test_movies_sort_a_to_z_by_default_with_a_header);
    RUN(test_movies_sort_by_recently_added_year_and_rating);
    RUN(test_the_letter_strip_is_only_for_a_to_z);
    RUN(test_series_sort_in_every_order);
    RUN(test_series_year_and_rating_are_not_just_the_recent_order);
    RUN(test_the_unwatched_filter_hides_watched_movies);
    RUN(test_the_unwatched_filter_hides_fully_watched_series_only);
    RUN(test_a_filter_that_leaves_nothing_says_so_and_menu_turns_it_off);
    RUN(test_an_empty_filtered_grid_keeps_focus_on_sort_through_a_reload);
    RUN(test_the_series_grid_says_every_series);
    RUN(test_sort_and_filter_survive_a_restart_separately_per_grid);
    RUN(test_focus_stays_on_the_same_title_across_a_sort_change);
    RUN(test_focus_goes_to_the_nearest_index_when_the_title_drops_out);
    RUN(test_up_from_the_top_row_reaches_the_header_and_down_comes_back);
    RUN(test_menu_on_a_poster_offers_the_sort_and_filter_hint);
    RUN(test_menu_on_a_series_poster_offers_the_hint_too);
    RUN(test_the_sort_and_filter_hint_reloads_nothing);
    RUN(test_the_strip_lists_every_letter_and_marks_the_empty_ones);
    RUN(test_right_from_the_last_column_enters_the_strip_and_ok_jumps_back);
    RUN(test_a_letter_with_no_titles_jumps_to_the_next_letter_that_has_one);
    RUN(test_a_letter_past_the_last_title_jumps_to_the_last_letter_that_has_one);
    RUN(test_left_and_back_leave_the_strip_without_jumping);
    RUN(test_the_letter_step_api_moves_between_letters_that_have_titles);
    RUN(test_letter_jump_index_is_pure_and_total);
    RUN(test_the_bench_reads_each_grids_saved_sort_and_filter);
    RUN(test_household_writes_count_the_householders_state_not_a_syncs);
    RUN(test_the_series_grid_moves_and_opens_like_the_movies_grid);
    RUN(test_first_and_last_from_the_header_or_the_strip_land_in_the_grid);
    return test_report();
}
