/* Focus and input fixes from the core-screens review (CS-5, CS-9, CS-10,
 * CS-11, CS-14, and the press nothing handles): an empty Home never ends
 * with focus nowhere, page keys do nothing under the rail, the Notices page
 * clamps its focus and is not stacked, the "Getting your library..." Quit
 * is clickable, and Shift alone does not stop focus moving into a Home that
 * fills. Actions and clicks in, the Screen Model out. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/tunables.h"
#include "harness.h"

#define COLS BS_POSTER_GRID_COLUMNS

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

static void mouse(bs_core *core, bs_mouse_kind kind, int section, int item)
{
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = kind,
                                           .target = {.overlay = model(core)->overlay.active,
                                                      .section = section, .item = item}});
}

static void serve(test_env *env, const fake_movie *movies, size_t count)
{
    fake_radarr_serve_movies(&env->http, movies, count);
}

static bs_core *start(test_env *env)
{
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* A Library whose only Movie has no file: Home is empty and the rail holds
 * focus. */
static bs_core *start_with_empty_home(test_env *env)
{
    fake_movie movies[] = {{.tmdb = 1, .title = "No File Yet", .year = 2020}};
    serve(env, movies, 1);
    return start(env);
}

/* Nothing but the rail has focus. */
static bool focus_nowhere_but_rail(bs_core *core)
{
    return model(core)->rail.focused && bs_model_focused(model(core)) == NULL;
}

/* ---- CS-5: an empty Home never ends with focus nowhere ----------------------------------------- */

static void test_select_on_the_current_rail_entry_of_an_empty_home_keeps_focus_on_the_rail(void)
{
    test_start_section = -1;
    test_env *env = test_env_new();
    bs_core *core = start_with_empty_home(env);
    CHECK(focus_nowhere_but_rail(core));
    press(core, BS_ACTION_SELECT); /* Home, the current entry */
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_HOME);
    press(core, BS_ACTION_DOWN); /* and Up/Down still work */
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_MOVIES);
    test_env_free(env);
}

static void test_clicking_the_current_rail_entry_of_an_empty_home_keeps_focus_on_the_rail(void)
{
    test_start_section = -1;
    test_env *env = test_env_new();
    bs_core *core = start_with_empty_home(env);
    mouse(core, BS_MOUSE_CLICK, BS_TARGET_RAIL, BS_RAIL_HOME);
    CHECK(focus_nowhere_but_rail(core));
    test_env_free(env);
}

static void test_back_from_the_notices_page_onto_an_empty_home_keeps_focus_on_the_rail(void)
{
    test_start_section = -1;
    test_env *env = test_env_new();
    bs_core *core = start_with_empty_home(env);
    bs_core_notice_raise(core, "test:a", "Something is wrong.");
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN); /* the notices entry */
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_ENTRY_COUNT);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(focus_nowhere_but_rail(core));
    test_env_free(env);
}

/* A press nothing handles (Shift alone) must not take the rail's "nobody
 * touched it" away: when the sync fills Home, focus moves in. */
static void test_a_press_nothing_handles_leaves_the_rail_to_give_focus_to_a_home_that_fills(void)
{
    test_start_section = -1;
    test_env *env = test_env_new();
    bs_core *core = start_with_empty_home(env);
    CHECK(focus_nowhere_but_rail(core));
    press(core, BS_ACTION_FAST_MODIFIER);
    CHECK(focus_nowhere_but_rail(core));
    fake_movie fresh[] = {{.tmdb = 2, .title = "Fresh", .year = 2026, .file = "/movies/x.mkv",
                           .date_added = "2026-11-08T00:00:00Z"}};
    serve(env, fresh, 1);
    bs_core_refresh_catalog(core);
    bs_core_tick(core);
    CHECK(!model(core)->rail.focused);
    CHECK(bs_model_focused(model(core)) != NULL);
    test_env_free(env);
}

/* ---- CS-9: page keys do nothing to hidden content while the rail has focus ------------------------ */

static void test_page_keys_under_the_rail_do_not_move_the_hidden_grid(void)
{
    test_start_section = BS_RAIL_MOVIES;
    test_env *env = test_env_new();
    fake_movie movies[40];
    char titles[40][16];
    for (int i = 0; i < 40; i++) {
        snprintf(titles[i], sizeof titles[i], "Movie %02d", i + 1);
        movies[i] = (fake_movie){.tmdb = 100 + i, .title = titles[i], .year = 2000, .file = "/m/x.mkv",
                                 .date_added = "2026-01-01T00:00:00Z"};
    }
    serve(env, movies, 40);
    bs_core *core = start(env);
    CHECK_INT(model(core)->focus.item, 0);
    for (int i = 0; i < COLS; i++)
        press(core, BS_ACTION_LEFT);
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_PAGE_DOWN);
    press(core, BS_ACTION_PAGE_DOWN);
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_RIGHT);
    CHECK(!model(core)->rail.focused);
    CHECK_INT(model(core)->focus.item, 0); /* where the Household left it */
    test_env_free(env);
}

/* ---- CS-10 and CS-11: the Notices page ---------------------------------------------------------- */

static bs_core *open_notices_page(test_env *env, int notices)
{
    fake_movie movies[] = {{.tmdb = 1, .title = "A", .year = 2020, .file = "/m/a.mkv",
                            .date_added = "2026-01-01T00:00:00Z"}};
    serve(env, movies, 1);
    bs_core *core = start(env);
    for (int i = 0; i < notices; i++) {
        char key[16], text[32];
        snprintf(key, sizeof key, "test:%d", i);
        snprintf(text, sizeof text, "Notice number %d.", i);
        bs_core_notice_raise(core, key, "%s", text);
    }
    for (int i = 0; i < COLS; i++)
        press(core, BS_ACTION_LEFT);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    return core;
}

static void test_the_notices_page_clamps_its_focus_when_notices_clear_themselves(void)
{
    test_start_section = BS_RAIL_MOVIES;
    test_env *env = test_env_new();
    bs_core *core = open_notices_page(env, 6);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    for (int i = 0; i < 5; i++)
        press(core, BS_ACTION_DOWN);
    CHECK_INT(model(core)->focus.item, 5);
    for (int i = 0; i < 4; i++) {
        char key[16];
        snprintf(key, sizeof key, "test:%d", i);
        bs_core_notice_clear(core, key);
    }
    CHECK_INT(model(core)->focus.item, 1); /* drawn on the new last row */
    press(core, BS_ACTION_UP);
    CHECK_INT(model(core)->focus.item, 0); /* the first Up moves it */
    test_env_free(env);
}

static void test_clicking_the_notices_entry_while_that_page_is_open_does_not_stack_another(void)
{
    test_start_section = BS_RAIL_MOVIES;
    test_env *env = test_env_new();
    bs_core *core = open_notices_page(env, 1);
    CHECK_INT(top_kind(core), BS_SCREEN_notices_page);
    CHECK_INT(model(core)->screen_count, 2);
    mouse(core, BS_MOUSE_CLICK, BS_TARGET_RAIL, BS_RAIL_ENTRY_COUNT);
    mouse(core, BS_MOUSE_CLICK, BS_TARGET_RAIL, BS_RAIL_ENTRY_COUNT);
    CHECK_INT(model(core)->screen_count, 2);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

/* ---- CS-14: "Getting your library..." failed variant ------------------------------------------- */

static void test_the_mouse_can_choose_quit_on_the_failed_library_wait(void)
{
    test_start_section = -1;
    test_env *env = test_env_new();
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    bs_core *core = start(env);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    const bs_model_section *buttons = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK(buttons && buttons->item_count == 2);
    int section = (int)(buttons - model(core)->sections);
    mouse(core, BS_MOUSE_CLICK, section, 1); /* Quit: not the focused button */
    CHECK(model(core)->quit_requested);
    CHECK(!model(core)->retry_requested);
    test_env_free(env);
}

int main(void)
{
    RUN(test_select_on_the_current_rail_entry_of_an_empty_home_keeps_focus_on_the_rail);
    RUN(test_clicking_the_current_rail_entry_of_an_empty_home_keeps_focus_on_the_rail);
    RUN(test_back_from_the_notices_page_onto_an_empty_home_keeps_focus_on_the_rail);
    RUN(test_a_press_nothing_handles_leaves_the_rail_to_give_focus_to_a_home_that_fills);
    RUN(test_page_keys_under_the_rail_do_not_move_the_hidden_grid);
    RUN(test_the_notices_page_clamps_its_focus_when_notices_clear_themselves);
    RUN(test_clicking_the_notices_entry_while_that_page_is_open_does_not_stack_another);
    RUN(test_the_mouse_can_choose_quit_on_the_failed_library_wait);
    return test_report();
}
