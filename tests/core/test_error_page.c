/*
 * The Error page (ticket 20): shown instead of the grid when a blocking
 * startup check fails or on first launch; Try again re-reads the config and
 * re-runs the checks, Quit quits, and it accepts every Action whatever the
 * bindings say. test_env_launch does what the CLI does at launch and for
 * Try again.
 */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "harness.h"

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

/* The sentences on the page, one per line. */
static char *sentences(bs_core *core)
{
    const bs_model_section *s = bs_model_find_section(model(core), BS_SECTION_ROW);
    char *all = bs_xstrdup("");
    for (size_t i = 0; s && i < s->item_count; i++) {
        char *next = bs_xasprintf("%s%s\n", all, s->items[i].lines[0]);
        free(all);
        all = next;
    }
    return all;
}

static const char *focused_button(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(model(core));
    return item ? item->lines[0] : NULL;
}

static void test_first_launch_shows_the_needs_setting_up_page_and_writes_the_template(void)
{
    test_env *env = test_env_new();
    bs_core *core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    char *text = sentences(core);
    char *expected = bs_xasprintf("bigscreen needs setting up: edit %s, then run bigscreen paths.\n", env->config_path);
    CHECK_STR(text, expected);
    free(expected);
    free(text);
    CHECK_STR(focused_button(core), "Try again");
    const bs_model_section *buttons = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK_INT(buttons->item_count, 2);
    CHECK_STR(buttons->items[1].lines[0], "Quit");
    test_env_free(env);
}

static void test_a_config_that_does_not_parse_lists_each_problem(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "config/bigscreen/config.toml", "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    bs_core *core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    char *text = sentences(core);
    CHECK_CONTAINS(text, "sonarr.api_key is missing.");
    CHECK_CONTAINS(text, "[radarr] is missing.");
    free(text);
    test_env_free(env);
}

static void test_a_good_config_goes_straight_to_the_grid(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "config/bigscreen/config.toml", test_minimal_config, 0600);
    bs_core *core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

static void test_try_again_re_reads_a_fixed_config_and_the_grid_appears(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.tmdb = 438631, .title = "Dune", .year = 2021, .file = "/movies/Dune.mkv",
                            .date_added = "2026-01-01T00:00:00Z"}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    test_env_write(env, "config/bigscreen/config.toml", "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    bs_core *core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    CHECK(!model(core)->retry_requested);

    press(core, BS_ACTION_SELECT); /* Try again is focused */
    CHECK(model(core)->retry_requested);
    CHECK(!model(core)->quit_requested);

    /* The Household fixes the file; the loop starts over with a new core. */
    test_env_write(env, "config/bigscreen/config.toml", test_minimal_config, 0600);
    core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(!model(core)->retry_requested);
    bs_core_tick(core);
    const bs_model_section *grid = bs_model_find_section(model(core), BS_SECTION_GRID);
    CHECK_INT(grid->item_count, 1);
    CHECK_STR(grid->items[0].lines[0], "Dune");
    test_env_free(env);
}

static void test_try_again_with_the_config_still_broken_shows_the_page_again(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "config/bigscreen/config.toml", "# nothing yet\n", 0600);
    bs_core *core = test_env_launch(env);
    press(core, BS_ACTION_SELECT);
    CHECK(model(core)->retry_requested);
    core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    CHECK(!model(core)->retry_requested);
    test_env_free(env);
}

static void test_try_again_after_first_launch_reports_the_template_keys_still_to_fill(void)
{
    test_env *env = test_env_new();
    bs_core *core = test_env_launch(env); /* writes the template */
    press(core, BS_ACTION_SELECT);
    core = test_env_launch(env);          /* nothing edited yet */
    char *text = sentences(core);
    CHECK_CONTAINS(text, "sonarr.url is missing.");
    free(text);
    test_env_free(env);
}

static void test_quit_and_back_quit(void)
{
    test_env *env = test_env_new();
    bs_core *core = test_env_launch(env);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_button(core), "Quit");
    press(core, BS_ACTION_SELECT);
    CHECK(model(core)->quit_requested);
    CHECK(!model(core)->retry_requested);
    core = test_env_launch(env);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->quit_requested);
    test_env_free(env);
}

static void test_the_page_takes_every_action_without_going_anywhere(void)
{
    test_env *env = test_env_new();
    bs_core *core = test_env_launch(env);
    const bs_action all[] = {BS_ACTION_UP, BS_ACTION_DOWN, BS_ACTION_LEFT, BS_ACTION_RIGHT, BS_ACTION_MENU,
                             BS_ACTION_LEFT};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
        press(core, all[i]);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    CHECK(!model(core)->rail.focused); /* no rail on this page */
    CHECK(!model(core)->overlay.active);
    CHECK(!model(core)->quit_requested);
    CHECK(!model(core)->retry_requested);
    test_env_free(env);
}

static void test_an_unwritable_cache_dir_is_a_blocking_failure(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "config/bigscreen/config.toml", test_minimal_config, 0600);
    fake_fs_fail(&env->fs, env->dirs.cache, 13 /* EACCES */);
    bs_core *core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    char *text = sentences(core);
    CHECK_CONTAINS(text, "bigscreen can't write to its cache folder");
    CHECK_CONTAINS(text, "Check that folder's permissions.");
    free(text);
    test_env_free(env);
}

/* A Windows host (the fake fs in the windows style): the page shows a
 * path_map to the way the admin wrote it, with backslashes. */
static void test_on_windows_the_page_shows_paths_with_backslashes(void)
{
    test_env *env = test_env_new();
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    test_env_mkdir(env, "drives/D/Media/TV");
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/tv\"\nto = 'D:\\Media\\TV'\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = '\\\\Vault\\Public\\Movies'\n",
                              test_minimal_config);
    test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
    bs_core *core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    char *text = sentences(core);
    CHECK_STR(text, "[[path_map]] rule 2 to \"\\\\Vault\\Public\\Movies\" doesn't exist. "
                    "Check that the Media Share is mounted, or fix the path.\n");
    free(text);
    free(toml);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_first_launch_shows_the_needs_setting_up_page_and_writes_the_template);
    RUN(test_a_config_that_does_not_parse_lists_each_problem);
    RUN(test_a_good_config_goes_straight_to_the_grid);
    RUN(test_try_again_re_reads_a_fixed_config_and_the_grid_appears);
    RUN(test_try_again_with_the_config_still_broken_shows_the_page_again);
    RUN(test_try_again_after_first_launch_reports_the_template_keys_still_to_fill);
    RUN(test_quit_and_back_quit);
    RUN(test_the_page_takes_every_action_without_going_anywhere);
    RUN(test_an_unwritable_cache_dir_is_a_blocking_failure);
    RUN(test_on_windows_the_page_shows_paths_with_backslashes);
    return test_report();
}
