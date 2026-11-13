/* The Movies grid in the Screen Model: Library membership, poster cards,
 * order, and moving focus with direction Actions. */
#include <stdlib.h>

#include "../test.h"
#include "core/tunables.h"
#include "harness.h"

#define COLS BS_POSTER_GRID_COLUMNS

static bs_core *start_and_sync(test_env *env)
{
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* Serves `count` Movies, all with files, titled "Movie 01", "Movie 02", ...
 * so A–Z order is the index order, then syncs. */
static bs_core *start_with_movies(test_env *env, size_t count)
{
    fake_movie *movies = bs_xcalloc(count, sizeof *movies);
    char **titles = bs_xcalloc(count, sizeof *titles);
    for (size_t i = 0; i < count; i++) {
        titles[i] = bs_xasprintf("Movie %02zu", i + 1);
        movies[i] = (fake_movie){.tmdb = 1000 + (long long)i, .title = titles[i], .year = 2000,
                                 .file = "/m/x.mkv", .date_added = "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&env->http, movies, count);
    for (size_t i = 0; i < count; i++)
        free(titles[i]);
    free(titles);
    free(movies);
    return start_and_sync(env);
}

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }

static const bs_model_section *grid(bs_core *core)
{
    return bs_model_find_section(bs_core_model(core), BS_SECTION_GRID);
}

/* The focused item's position in the grid, or -1. */
static int focused_index(bs_core *core)
{
    const bs_screen_model *m = bs_core_model(core);
    const bs_model_section *g = bs_model_find_section(m, BS_SECTION_GRID);
    if (!g || m->focus.section < 0 || &m->sections[m->focus.section] != g)
        return -1;
    return m->focus.item;
}

static const char *focused_title(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(bs_core_model(core));
    return item ? item->lines[0] : NULL;
}

/* ---- What the grid shows ---------------------------------------------- */

static void test_the_movies_grid_is_on_screen_with_poster_cards(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.id = 7, .tmdb = 603, .title = "The Matrix", .sort_title = "matrix", .year = 1999, .file = "/m/m.mkv",
         .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = start_and_sync(env);
    const bs_screen_model *m = bs_core_model(core);
    CHECK_INT(m->screen_count, 1);
    CHECK(bs_model_top(m) && bs_model_top(m)->kind == BS_SCREEN_movies_grid);
    const bs_model_section *g = grid(core);
    CHECK(g != NULL);
    if (g && g->item_count == 1) {
        CHECK_STR(g->title, "Movies");
        CHECK_INT(g->columns, COLS);
        const bs_model_item *item = &g->items[0];
        CHECK_INT(item->card, BS_CARD_POSTER);
        CHECK_INT(item->subject.kind, BS_SUBJECT_MOVIE);
        CHECK_STR(item->subject.key, "tmdb:603");
        CHECK_STR(item->lines[0], "The Matrix");
        CHECK_STR(item->lines[1], "1999");
        CHECK(item->images[BS_IMAGE_POSTER] != NULL);
        CHECK(item->images[BS_IMAGE_CLEARLOGO] == NULL);
        CHECK(!item->watched && !item->unplayable && !item->disabled && item->progress == 0);
    } else {
        CHECK_AT(0, __FILE__, __LINE__, "expected one poster");
    }
    test_env_free(env);
}

static void test_only_movies_with_a_file_are_in_the_library(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 1, .title = "Alien", .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 2, .title = "Aliens"},
        {.tmdb = 3, .title = "Alien 3", .file = "/m/c.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 3);
    bs_core *core = start_and_sync(env);
    const bs_model_section *g = grid(core);
    CHECK_INT(g ? g->item_count : 0, 2);
    for (size_t i = 0; g && i < g->item_count; i++)
        CHECK_NOT_CONTAINS(g->items[i].subject.key, "tmdb:2");

    /* The file arrives: now it is in the Library. */
    movies[1].file = "/m/b.mkv";
    movies[1].date_added = "2026-11-08T00:00:00Z";
    fake_radarr_serve_movies(&env->http, movies, 3);
    core = start_and_sync(env);
    CHECK_INT(grid(core) ? grid(core)->item_count : 0, 3);
    test_env_free(env);
}

static void test_the_grid_is_a_to_z_by_sort_title(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 1, .title = "Zodiac", .file = "/m/z.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 2, .title = "The Abyss", .sort_title = "abyss", .file = "/m/a.mkv",
         .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 3, .title = "Memento", .file = "/m/m.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 3);
    bs_core *core = start_and_sync(env);
    const bs_model_section *g = grid(core);
    if (g && g->item_count == 3) {
        CHECK_STR(g->items[0].lines[0], "The Abyss");
        CHECK_STR(g->items[1].lines[0], "Memento");
        CHECK_STR(g->items[2].lines[0], "Zodiac");
    } else {
        CHECK_AT(0, __FILE__, __LINE__, "expected three posters");
    }
    test_env_free(env);
}

static void test_the_grid_shows_the_local_catalog_before_the_sync(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    test_env_stop(env);
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env); /* no tick: the sync hasn't run */
    CHECK_INT(grid(core) ? grid(core)->item_count : 0, 3);
    CHECK_STR(focused_title(core), "Movie 01");
    test_env_free(env);
}

static void test_an_empty_library_has_an_empty_grid_and_no_focus(void)
{
    test_env *env = test_env_new();
    fake_radarr_serve_movies(&env->http, NULL, 0);
    bs_core *core = start_and_sync(env);
    CHECK_INT(grid(core) ? grid(core)->item_count : 99, 0);
    CHECK_STR(grid(core) ? grid(core)->empty_text : NULL, "No Movies yet");
    CHECK(bs_model_focused(bs_core_model(core)) == NULL);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_DOWN);
    CHECK(bs_model_focused(bs_core_model(core)) == NULL);
    test_env_free(env);
}

/* ---- Moving focus ----------------------------------------------------- */

static void test_focus_starts_on_the_first_poster(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 10);
    CHECK_INT(focused_index(core), 0);
    CHECK_STR(focused_title(core), "Movie 01");
    test_env_free(env);
}

static void test_directions_move_through_the_grid(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3 * COLS);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), 1);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(focused_index(core), 1 + COLS);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(focused_index(core), 1 + 2 * COLS);
    press(core, BS_ACTION_LEFT);
    CHECK_INT(focused_index(core), 2 * COLS);
    press(core, BS_ACTION_UP);
    CHECK_INT(focused_index(core), COLS);
    CHECK_STR(focused_title(core), "Movie 08");
    test_env_free(env);
}

static void test_focus_never_wraps_at_the_edges(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 2 * COLS);

    press(core, BS_ACTION_LEFT); /* left edge: focus goes to the rail (07), never to another row */
    CHECK_INT(focused_index(core), -1);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), 0);
    press(core, BS_ACTION_UP); /* top edge: the header above */
    CHECK_INT(focused_index(core), -1);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(focused_index(core), 0);

    for (int i = 0; i < COLS + 3; i++) /* right edge: never onto the next row (then the letter strip) */
        press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), -1);
    press(core, BS_ACTION_LEFT);
    CHECK_INT(focused_index(core), COLS - 1);

    press(core, BS_ACTION_DOWN);
    CHECK_INT(focused_index(core), 2 * COLS - 1);
    press(core, BS_ACTION_DOWN); /* bottom edge */
    CHECK_INT(focused_index(core), 2 * COLS - 1);
    press(core, BS_ACTION_RIGHT); /* the letter strip */
    press(core, BS_ACTION_LEFT);
    CHECK_INT(focused_index(core), 2 * COLS - 1);

    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_LEFT); /* left edge of a later row: never onto the row above */
    for (int i = 0; i < COLS + 3; i++)
        press(core, BS_ACTION_LEFT);
    CHECK_INT(focused_index(core), -1); /* on the rail */
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), 0);
    test_env_free(env);
}

static void test_down_into_a_short_last_row_lands_on_its_last_poster(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, COLS + 2); /* last row has 2 */
    for (int i = 0; i < COLS - 1; i++)
        press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), COLS - 1);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(focused_index(core), COLS + 1);
    press(core, BS_ACTION_RIGHT); /* end of the Library: the letter strip */
    press(core, BS_ACTION_LEFT);
    CHECK_INT(focused_index(core), COLS + 1);
    press(core, BS_ACTION_UP);
    CHECK_INT(focused_index(core), 1);
    test_env_free(env);
}

static void test_a_single_row_does_not_move_vertically(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(focused_index(core), 0);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), 2);
    press(core, BS_ACTION_DOWN); /* a single row: nowhere down */
    CHECK_INT(focused_index(core), 2);
    test_env_free(env);
}

static void test_other_actions_leave_focus_alone(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 10);
    press(core, BS_ACTION_RIGHT);
    for (int a = 0; a < BS_ACTION_COUNT; a++)
        /* Back goes to the rail, Select to the Movie page, Menu opens the Menu,
         * Search (`/`) opens Search, page_* move a screen (ticket 23), Home
         * opens Home, first / last go to the ends (CS-4). */
        if (!bs_action_is_direction((bs_action)a) && a != BS_ACTION_BACK && a != BS_ACTION_SELECT &&
            a != BS_ACTION_MENU && a != BS_ACTION_SEARCH && a != BS_ACTION_PAGE_UP && a != BS_ACTION_PAGE_DOWN &&
            a != BS_ACTION_HOME && a != BS_ACTION_FIRST && a != BS_ACTION_LAST)
            press(core, (bs_action)a);
    CHECK_INT(focused_index(core), 1);
    CHECK_INT(bs_core_model(core)->screen_count, 1);
    test_env_free(env);
}

/* first / last (Home and End on a keyboard): the first and last poster (CS-4). */
static void test_first_and_last_go_to_the_ends_of_the_grid(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 17);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_LAST);
    CHECK_INT(focused_index(core), 16);
    CHECK_STR(focused_title(core), "Movie 17");
    press(core, BS_ACTION_FIRST);
    CHECK_INT(focused_index(core), 0);
    CHECK_STR(focused_title(core), "Movie 01");
    CHECK_INT(bs_core_model(core)->screen_count, 1);
    test_env_free(env);
}

/* A press that changes nothing is ignored: no new model, no frame. */
static void test_first_at_the_first_poster_changes_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 10);
    CHECK_INT(focused_index(core), 0);
    uint64_t r0 = bs_core_model(core)->revision;
    press(core, BS_ACTION_FIRST);
    CHECK(bs_core_model(core)->revision == r0);
    CHECK_INT(focused_index(core), 0);
    press(core, BS_ACTION_LAST);
    uint64_t r1 = bs_core_model(core)->revision;
    CHECK(r1 != r0);
    CHECK_INT(focused_index(core), 9);
    press(core, BS_ACTION_LAST);
    CHECK(bs_core_model(core)->revision == r1);
    test_env_free(env);
}

/* The renderer redraws only when the model's revision moves. */
static void test_the_revision_moves_only_when_the_model_changes(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 10);
    uint64_t r0 = bs_core_model(core)->revision;
    CHECK(bs_core_model(core)->revision == r0); /* reading again is no change */
    press(core, BS_ACTION_FAST_MODIFIER);       /* nothing wants it */
    bs_core_tick(core);                         /* nothing due */
    CHECK(bs_core_model(core)->revision == r0);
    press(core, BS_ACTION_RIGHT);
    uint64_t r1 = bs_core_model(core)->revision;
    CHECK(r1 != r0);
    press(core, BS_ACTION_PAGE_UP); /* already on the top row: nothing changes */
    CHECK(bs_core_model(core)->revision == r1);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_the_movies_grid_is_on_screen_with_poster_cards);
    RUN(test_only_movies_with_a_file_are_in_the_library);
    RUN(test_the_grid_is_a_to_z_by_sort_title);
    RUN(test_the_grid_shows_the_local_catalog_before_the_sync);
    RUN(test_an_empty_library_has_an_empty_grid_and_no_focus);
    RUN(test_focus_starts_on_the_first_poster);
    RUN(test_directions_move_through_the_grid);
    RUN(test_focus_never_wraps_at_the_edges);
    RUN(test_down_into_a_short_last_row_lands_on_its_last_poster);
    RUN(test_a_single_row_does_not_move_vertically);
    RUN(test_other_actions_leave_focus_alone);
    RUN(test_first_and_last_go_to_the_ends_of_the_grid);
    RUN(test_first_at_the_first_poster_changes_nothing);
    RUN(test_the_revision_moves_only_when_the_model_changes);
    return test_report();
}
