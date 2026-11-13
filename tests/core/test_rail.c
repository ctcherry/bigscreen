/* The rail, Back and Exit: moving between sections, where focus goes and
 * comes back, the "Exit bigscreen?" confirm, and that nothing wraps. All
 * through Actions in and the Screen Model out. */
#include <stdlib.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/rail.h"
#include "core/tunables.h"
#include "harness.h"

#define COLS BS_POSTER_GRID_COLUMNS

/* 20 Movies "Movie 01".. so the grid has three rows (the last one short). */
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
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }

static void press_n(bs_core *core, bs_action action, int n)
{
    while (n-- > 0)
        press(core, action);
}

static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }
static int focused_index(bs_core *core) { return model(core)->focus.item; }
/* The focused item's label: the overlay's (Exit confirm) while one is up. */
static const char *focused_line(bs_core *core)
{
    const bs_screen_model *m = model(core);
    const bs_model_item *item = m->overlay.active ? bs_model_overlay_focused(m) : bs_model_focused(m);
    return item ? item->lines[0] : NULL;
}

/* Left from the leftmost column, onto the rail. */
static void to_rail(bs_core *core)
{
    press_n(core, BS_ACTION_LEFT, COLS);
    CHECK(model(core)->rail.focused);
}

/* ---- The rail in the model ----------------------------------------------- */

static void test_the_rail_is_in_the_model_collapsed_with_movies_current(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    const bs_model_rail *r = &model(core)->rail;
    CHECK_STR(r->labels[BS_RAIL_HOME], "Home");
    CHECK_STR(r->labels[BS_RAIL_MOVIES], "Movies");
    CHECK_STR(r->labels[BS_RAIL_SERIES], "Series");
    CHECK_STR(r->labels[BS_RAIL_SEARCH], "Search");
    CHECK_INT(r->current, BS_RAIL_MOVIES);
    CHECK(!r->focused && !r->expanded);
    CHECK_INT(r->focus_entry, -1);
    CHECK_INT(model(core)->screen_count, 1); /* the rail is chrome, not a screen */
    CHECK(!model(core)->quit_requested);
    test_env_free(env);
}

/* ---- Content to rail and back ------------------------------------------------ */

static void test_left_from_the_leftmost_column_moves_focus_to_the_rail(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press(core, BS_ACTION_LEFT); /* already column 0 */
    const bs_model_rail *r = &model(core)->rail;
    CHECK(r->focused && r->expanded);
    CHECK_INT(r->focus_entry, BS_RAIL_MOVIES); /* starts on the current section */
    CHECK_INT(r->current, BS_RAIL_MOVIES);
    CHECK(bs_model_focused(model(core)) == NULL); /* content has let go */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

static void test_left_in_a_later_column_moves_within_the_grid_not_to_the_rail(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press_n(core, BS_ACTION_RIGHT, 3);
    press(core, BS_ACTION_LEFT);
    CHECK(!model(core)->rail.focused);
    CHECK_INT(focused_index(core), 2);
    test_env_free(env);
}

static void test_right_from_the_rail_returns_to_the_contents_last_focus(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press(core, BS_ACTION_DOWN);
    press_n(core, BS_ACTION_RIGHT, 2);
    press_n(core, BS_ACTION_LEFT, 2); /* column 0 of row 2 */
    press(core, BS_ACTION_LEFT);      /* to the rail */
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_RIGHT);
    CHECK(!model(core)->rail.focused && !model(core)->rail.expanded);
    CHECK_INT(focused_index(core), COLS); /* row 2, column 0 */
    CHECK_STR(focused_line(core), "Movie 08");

    /* Not at column 0 when it left: back to exactly where it was. */
    press_n(core, BS_ACTION_RIGHT, 3);
    press(core, BS_ACTION_BACK); /* to the rail from anywhere in the grid */
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), COLS + 3);
    test_env_free(env);
}

static void test_while_the_rail_has_focus_content_actions_do_not_reach_the_grid(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), 0); /* the grid never moved */
    test_env_free(env);
}

/* ---- On the rail ------------------------------------------------------------------ */

static void test_up_and_down_move_the_cursor_and_never_wrap(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_MOVIES);
    press(core, BS_ACTION_UP);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_HOME);
    press_n(core, BS_ACTION_UP, 3); /* top: stays */
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_HOME);
    press_n(core, BS_ACTION_DOWN, 3);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_SEARCH);
    press_n(core, BS_ACTION_DOWN, 3); /* bottom: stays */
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_SEARCH);
    /* Moving the cursor does not change the section. */
    CHECK_INT(model(core)->rail.current, BS_RAIL_MOVIES);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

/* first / last (Home and End on a keyboard) while the rail has focus: its
 * first and last entry, the Notices entry when there is one (CS-4). The
 * grid behind it never moves. */
static void test_first_and_last_move_the_rail_cursor_while_it_has_focus(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press(core, BS_ACTION_RIGHT); /* poster 1, so the grid's first would be a move */
    press(core, BS_ACTION_BACK);  /* to the rail, leaving the grid on poster 1 */
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_MOVIES);
    press(core, BS_ACTION_LAST);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_SEARCH);
    press(core, BS_ACTION_FIRST);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_HOME);
    bs_core_notice_raise(core, "test-a", "First.");
    press(core, BS_ACTION_LAST);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_ENTRY_COUNT); /* "1 notice" */
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.current, BS_RAIL_MOVIES);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    press(core, BS_ACTION_FIRST);
    press(core, BS_ACTION_RIGHT);
    CHECK_INT(focused_index(core), 1); /* the grid never moved */
    test_env_free(env);
}

/* `home` (a remote's Home key) opens the Home section from anywhere with a
 * rail and no Menu or dialog over it (CS-4). */
static void test_home_opens_the_home_section_from_anywhere(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    press(core, BS_ACTION_HOME); /* from the Movies grid */
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(model(core)->rail.current, BS_RAIL_HOME);
    CHECK_INT(model(core)->screen_count, 1);
    press(core, BS_ACTION_HOME); /* on Home already: stays */
    CHECK_INT(top_kind(core), BS_SCREEN_home);

    press(core, BS_ACTION_LEFT); /* to the rail (Home's rows are empty: maybe already there) */
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT); /* Movies */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    press(core, BS_ACTION_HOME); /* from a Movie page: it is popped */
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(model(core)->screen_count, 1);
    press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT); /* back to Movies: the page is gone, the grid kept its place */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK_INT(model(core)->screen_count, 1);

    press(core, BS_ACTION_SEARCH);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    press(core, BS_ACTION_HOME); /* from Search */
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(!bs_core_rail(core)->search_back); /* Back from Search later does not come here */

    press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT); /* Movies */
    press(core, BS_ACTION_SELECT); /* a Movie page */
    press(core, BS_ACTION_MENU);
    CHECK(model(core)->overlay.active);
    press(core, BS_ACTION_HOME); /* not while the Menu is up */
    CHECK(model(core)->overlay.active);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    CHECK_INT(model(core)->rail.current, BS_RAIL_MOVIES);
    test_env_free(env);

    env = test_env_new();
    core = test_env_launch(env); /* no config: the Error page */
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    press(core, BS_ACTION_HOME); /* not on the Error page */
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    CHECK_INT(model(core)->screen_count, 1);
    test_env_free(env);
}

static void test_left_on_the_rail_goes_nowhere(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press_n(core, BS_ACTION_LEFT, 3);
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_MOVIES);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(!model(core)->quit_requested);
    test_env_free(env);
}

static void test_select_opens_a_section_and_hands_focus_to_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_DOWN); /* Series */
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_grid);
    CHECK_INT(model(core)->screen_count, 1);
    CHECK_INT(model(core)->rail.current, BS_RAIL_SERIES);
    CHECK(!model(core)->rail.focused && !model(core)->rail.expanded);
    CHECK_STR(model(core)->sections[0].title, "Series");

    to_rail(core);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_SERIES); /* cursor starts on the current section */
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    CHECK_INT(model(core)->rail.current, BS_RAIL_SEARCH);

    to_rail(core);
    press_n(core, BS_ACTION_UP, 3);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(model(core)->rail.current, BS_RAIL_HOME);
    /* These Movies arrived long ago and nothing is watched: Home's rows are
     * all empty, so it says so and the rail keeps focus (test_home.c). */
    CHECK_STR(model(core)->sections[0].empty_text, "Pick something from Movies or Series to get started.");
    CHECK(model(core)->rail.focused);
    test_env_free(env);
}

/* Spec: grid position is kept while bigscreen runs; grids start where they were left. */
static void test_opening_movies_again_returns_to_where_the_grid_was_left(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press_n(core, BS_ACTION_RIGHT, 2);
    press(core, BS_ACTION_DOWN);
    to_rail(core);
    press(core, BS_ACTION_UP); /* Home */
    press(core, BS_ACTION_SELECT);
    to_rail(core);
    press(core, BS_ACTION_DOWN); /* Movies */
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    /* to_rail walked Left to the row's first poster before reaching the rail. */
    CHECK_INT(focused_index(core), COLS);
    CHECK_STR(focused_line(core), "Movie 08");
    CHECK_INT(bs_model_find_section(model(core), BS_SECTION_GRID)->item_count, 20);
    CHECK_INT(model(core)->screen_count, 1);
    test_env_free(env);
}

static void test_select_on_the_current_section_just_returns_to_its_content(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press_n(core, BS_ACTION_RIGHT, 4);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_SELECT);
    CHECK(!model(core)->rail.focused);
    CHECK_INT(focused_index(core), 4); /* not reloaded */
    test_env_free(env);
}

/* ---- Placeholder sections ------------------------------------------------------------- */

static void test_placeholder_sections_hand_left_and_back_to_the_rail(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    /* Search has a keyboard to focus: see test_search.c. Home is no longer
     * a placeholder: test_home.c. */
    bs_screen_kind kinds[] = {BS_SCREEN_series_grid};
    int entries[] = {BS_RAIL_SERIES};
    for (int i = 0; i < 1; i++) {
        to_rail(core);
        press_n(core, BS_ACTION_UP, 3);
        press_n(core, BS_ACTION_DOWN, entries[i]);
        press(core, BS_ACTION_SELECT);
        CHECK_INT(top_kind(core), kinds[i]);
        CHECK(bs_model_focused(model(core)) == NULL);
        press(core, BS_ACTION_LEFT);
        CHECK(model(core)->rail.focused);
        press(core, BS_ACTION_RIGHT);
        press(core, BS_ACTION_BACK);
        CHECK(model(core)->rail.focused);
        CHECK_INT(model(core)->rail.focus_entry, entries[i]);
        CHECK_INT(top_kind(core), kinds[i]); /* Back didn't leave the section */
        press(core, BS_ACTION_RIGHT);
    }
    test_env_free(env);
}

/* ---- Back and Exit -------------------------------------------------------------------- */

static void test_back_from_content_goes_to_the_rail(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press_n(core, BS_ACTION_DOWN, 2);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->screen_count, 1);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(!model(core)->quit_requested);
    test_env_free(env);
}

static void test_back_on_the_rail_asks_to_exit_with_no_as_the_default(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_BACK);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_exit_confirm);
    CHECK_INT(m->screen_count, 2);
    CHECK_INT(m->screens[0].kind, BS_SCREEN_movies_grid);
    CHECK(m->overlay.active); /* drawn over the section, which stays beneath */
    CHECK(bs_model_find_section(m, BS_SECTION_GRID) != NULL);
    CHECK_INT(m->focus.item, -1);
    const bs_model_section *s = bs_model_overlay_find_section(m, BS_SECTION_BUTTONS);
    CHECK(s != NULL);
    if (s && s->item_count == 2) {
        CHECK_STR(s->title, "Exit bigscreen?");
        CHECK_STR(s->items[0].lines[0], "No");
        CHECK_STR(s->items[1].lines[0], "Yes");
    } else {
        CHECK_AT(0, __FILE__, __LINE__, "expected two buttons");
    }
    CHECK_STR(focused_line(core), "No");
    CHECK(!m->quit_requested);
    CHECK(!m->rail.focused && !m->rail.expanded); /* the rail stands back while asking */
    test_env_free(env);
}

static void test_select_on_the_default_stays_and_returns_to_the_rail(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_SELECT); /* No */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK_INT(model(core)->screen_count, 1);
    CHECK(model(core)->rail.focused);
    CHECK(!model(core)->quit_requested);
    test_env_free(env);
}

static void test_back_on_the_confirm_means_no(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(model(core)->rail.focused);
    CHECK(!model(core)->quit_requested);
    /* ...and it can be asked again. */
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_exit_confirm);
    CHECK_STR(focused_line(core), "No"); /* default again */
    test_env_free(env);
}

static void test_yes_requests_quit(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Yes");
    CHECK(!model(core)->quit_requested); /* moving to Yes is not confirming */
    press(core, BS_ACTION_SELECT);
    CHECK(model(core)->quit_requested);
    test_env_free(env);
}

static void test_the_confirm_buttons_never_wrap(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_BACK);
    press_n(core, BS_ACTION_LEFT, 3);
    CHECK_STR(focused_line(core), "No");
    press_n(core, BS_ACTION_RIGHT, 3);
    CHECK_STR(focused_line(core), "Yes");
    press_n(core, BS_ACTION_UP, 2);
    press_n(core, BS_ACTION_DOWN, 2);
    CHECK_STR(focused_line(core), "Yes");
    press(core, BS_ACTION_LEFT);
    CHECK_STR(focused_line(core), "No");
    CHECK(!model(core)->quit_requested);
    CHECK_INT(top_kind(core), BS_SCREEN_exit_confirm);
    test_env_free(env);
}

static void test_the_rail_ignores_actions_while_the_confirm_is_up(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    to_rail(core);
    press(core, BS_ACTION_UP); /* cursor on Movies -> Home */
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_SELECT); /* No: the rail is back where it was */
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_HOME);
    CHECK_INT(model(core)->rail.current, BS_RAIL_MOVIES);
    test_env_free(env);
}

/* ---- No wrapping anywhere ------------------------------------------------------------- */

static void test_focus_never_wraps_from_the_grid_to_the_rail_except_with_left_and_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 4 * COLS);
    press_n(core, BS_ACTION_RIGHT, COLS - 1); /* right edge */
    CHECK(!model(core)->rail.focused);
    CHECK_INT(focused_index(core), COLS - 1);
    press_n(core, BS_ACTION_RIGHT, 3); /* the letter strip, the end of the screen */
    CHECK(!model(core)->rail.focused);
    press(core, BS_ACTION_LEFT);
    CHECK_INT(focused_index(core), COLS - 1);
    press_n(core, BS_ACTION_DOWN, 5);
    CHECK(!model(core)->rail.focused);
    press_n(core, BS_ACTION_UP, 5); /* the header, the top of the screen */
    CHECK(!model(core)->rail.focused);
    press(core, BS_ACTION_DOWN);
    CHECK_INT(focused_index(core), COLS - 1);
    test_env_free(env);
}

static void test_an_empty_library_still_reaches_the_rail(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 0);
    CHECK(bs_model_focused(model(core)) == NULL);
    press(core, BS_ACTION_LEFT);
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_exit_confirm);
    test_env_free(env);
}

/* ---- Where the rail is (D-stalls section 7) -------------------------------- */

/* The rail is present, and the mouse can reach it, exactly as the model says. */
static void check_rail(bs_core *core, bool present)
{
    CHECK(model(core)->rail.present == present);
    CHECK(bs_core_rail_present(core) == present);
    if (present)
        return;
    bs_screen_kind kind = top_kind(core);
    CHECK(!bs_rail_focus(core, bs_core_rail(core), BS_RAIL_HOME));
    CHECK(!bs_rail_activate(core, bs_core_rail(core), BS_RAIL_MOVIES));
    CHECK_INT(top_kind(core), kind); /* nothing switched away from it */
    CHECK(!model(core)->rail.focused);
}

static void test_the_rail_is_present_beside_sections_and_pages_only(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3);
    check_rail(core, true); /* the Movies grid */
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    check_rail(core, true);
    press(core, BS_ACTION_MENU);
    CHECK(model(core)->overlay.active);
    check_rail(core, true); /* the page under the Menu has it */
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_SELECT); /* Play */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    check_rail(core, false);
    test_env_free(env);

    env = test_env_new();
    core = test_env_launch(env); /* no config: the Error page */
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    check_rail(core, false);
    test_env_free(env);

    env = test_env_new();
    env->http.hold = true; /* the first sync's answers wait: "Getting your library…" */
    core = test_env_start(env);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    check_rail(core, false);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_the_rail_is_in_the_model_collapsed_with_movies_current);
    RUN(test_left_from_the_leftmost_column_moves_focus_to_the_rail);
    RUN(test_left_in_a_later_column_moves_within_the_grid_not_to_the_rail);
    RUN(test_right_from_the_rail_returns_to_the_contents_last_focus);
    RUN(test_while_the_rail_has_focus_content_actions_do_not_reach_the_grid);
    RUN(test_up_and_down_move_the_cursor_and_never_wrap);
    RUN(test_first_and_last_move_the_rail_cursor_while_it_has_focus);
    RUN(test_home_opens_the_home_section_from_anywhere);
    RUN(test_left_on_the_rail_goes_nowhere);
    RUN(test_select_opens_a_section_and_hands_focus_to_it);
    RUN(test_opening_movies_again_returns_to_where_the_grid_was_left);
    RUN(test_select_on_the_current_section_just_returns_to_its_content);
    RUN(test_placeholder_sections_hand_left_and_back_to_the_rail);
    RUN(test_back_from_content_goes_to_the_rail);
    RUN(test_back_on_the_rail_asks_to_exit_with_no_as_the_default);
    RUN(test_select_on_the_default_stays_and_returns_to_the_rail);
    RUN(test_back_on_the_confirm_means_no);
    RUN(test_yes_requests_quit);
    RUN(test_the_confirm_buttons_never_wrap);
    RUN(test_the_rail_ignores_actions_while_the_confirm_is_up);
    RUN(test_focus_never_wraps_from_the_grid_to_the_rail_except_with_left_and_back);
    RUN(test_an_empty_library_still_reaches_the_rail);
    RUN(test_the_rail_is_present_beside_sections_and_pages_only);
    return test_report();
}
