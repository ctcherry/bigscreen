/*
 * The mouse's edge scroll on Home's rows (Windows ticket 47), through the
 * core on the fake Clock: the renderer reports the zone the pointer is in
 * (bs_raw_mouse.edge) with each move; resting there BS_EDGE_DWELL_MS
 * starts stepping focus a card at a time every BS_EDGE_STEP_MS; crossing
 * faster doesn't scroll; leaving, a click, the wheel or a key stops it
 * at once. Hover elsewhere moves focus and marks it as the pointer's
 * (focus_by_pointer), which a key clears.
 */
#include <stdlib.h>

#include "../test.h"
#include "core/tunables.h"
#include "harness.h"

#define ROW_LEN 20 /* BS_HOME_ROW_CAP */

static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static int focus_item(bs_core *core) { return model(core)->focus.item; }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

/* Home with one row, Recently Added Movies, of ROW_LEN poster cards. */
static bs_core *start(test_env *env)
{
    fake_movie movies[ROW_LEN];
    char *added[ROW_LEN];
    for (int i = 0; i < ROW_LEN; i++) {
        added[i] = bs_xasprintf("2026-11-08T%02d:00:00Z", i);
        movies[i] = (fake_movie){.tmdb = 100 + i, .title = "A Movie", .year = 2020, .file = "/movies/x.mkv",
                                 .date_added = added[i]};
    }
    fake_radarr_serve_movies(&env->http, movies, ROW_LEN);
    for (int i = 0; i < ROW_LEN; i++)
        free(added[i]);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static int row(bs_core *core)
{
    const bs_model_section *s = bs_model_find_section(model(core), BS_SECTION_ROW);
    return s ? (int)(s - model(core)->sections) : -1;
}

/* Runs the Clock on in 10 ms steps, ticking the core when it is due. */
static void advance(test_env *env, bs_core *core, int64_t ms)
{
    for (int64_t t = 0; t < ms; t += 10) {
        fake_clock_advance(&env->clock, 10);
        int64_t dl = bs_core_next_deadline_ms(core);
        if (dl >= 0 && env->clock.monotonic_ms >= dl)
            bs_core_tick(core);
    }
}

/* A move onto card `item` of the row (-1: over nothing), in zone `dir`
 * (0: none) whose first step brings card `edge_item` in. */
static void move(bs_core *core, int item, int dir, int edge_item)
{
    int s = row(core);
    bs_raw_mouse e = {.kind = BS_MOUSE_MOVED,
                      .target = {.section = item < 0 ? BS_TARGET_NONE : s, .item = item},
                      .edge = {.dir = dir, .section = dir ? s : -1, .item = dir ? edge_item : -1}};
    bs_core_on_mouse(core, &e);
}

static void test_a_pointer_crossing_a_zone_faster_than_the_dwell_does_not_scroll(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(row(core) >= 0);
    CHECK_INT(focus_item(core), 0);
    move(core, 7, +1, 8); /* into the right zone, over card 7's edge */
    CHECK_INT(focus_item(core), 0); /* the zone takes the move: no hover focus */
    advance(env, core, BS_EDGE_DWELL_MS - 10);
    move(core, 6, 0, -1); /* out again, onto card 6 */
    CHECK_INT(focus_item(core), 6);
    advance(env, core, 3000);
    CHECK_INT(focus_item(core), 6);
    test_env_free(env);
}

static void test_resting_in_the_right_zone_scrolls_a_card_per_step_to_the_end(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    move(core, 7, +1, 8);
    advance(env, core, BS_EDGE_DWELL_MS - 10);
    CHECK_INT(focus_item(core), 0);
    advance(env, core, 10);
    CHECK_INT(focus_item(core), 8); /* the card coming in from the right */
    CHECK(model(core)->focus_by_pointer);
    advance(env, core, BS_EDGE_STEP_MS - 10);
    CHECK_INT(focus_item(core), 8);
    advance(env, core, 10);
    CHECK_INT(focus_item(core), 9);
    /* Moving within the zone changes nothing. */
    move(core, 15, +1, 16);
    advance(env, core, BS_EDGE_STEP_MS);
    CHECK_INT(focus_item(core), 10);
    /* ~2.5 cards a second: 4 seconds more reaches the row's end, and it stays there. */
    advance(env, core, 4000);
    CHECK_INT(focus_item(core), ROW_LEN - 1);
    test_env_free(env);
}

static void test_moving_within_a_zone_keeps_the_dwell_running(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    move(core, 7, +1, 8);
    advance(env, core, BS_EDGE_DWELL_MS / 2);
    move(core, 7, +1, 8); /* a little further in the same zone */
    advance(env, core, BS_EDGE_DWELL_MS / 2);
    CHECK_INT(focus_item(core), 8);
    test_env_free(env);
}

static void test_leaving_the_zone_stops_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    move(core, 7, +1, 8);
    advance(env, core, BS_EDGE_DWELL_MS + BS_EDGE_STEP_MS);
    CHECK_INT(focus_item(core), 9);
    move(core, -1, 0, -1); /* out of the zone, over nothing */
    advance(env, core, 3000);
    CHECK_INT(focus_item(core), 9);
    test_env_free(env);
}

static void test_the_left_zone_scrolls_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    for (int i = 0; i < 12; i++)
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT});
    CHECK_INT(focus_item(core), 12);
    CHECK(!model(core)->focus_by_pointer);
    move(core, 11, -1, 10); /* the row slid to 11: card 10 is under the left area */
    advance(env, core, BS_EDGE_DWELL_MS + 2 * BS_EDGE_STEP_MS);
    CHECK_INT(focus_item(core), 8);
    test_env_free(env);
}

static void test_the_wheel_or_a_key_stops_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    /* A key. */
    move(core, 7, +1, 8);
    advance(env, core, BS_EDGE_DWELL_MS);
    CHECK_INT(focus_item(core), 8);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_LEFT});
    CHECK_INT(focus_item(core), 7);
    CHECK(!model(core)->focus_by_pointer);
    advance(env, core, 2000);
    CHECK_INT(focus_item(core), 7);
    /* The wheel, on a fresh dwell (the pointer comes back into the zone). */
    move(core, 6, 0, -1);
    move(core, 7, +1, 8);
    advance(env, core, BS_EDGE_DWELL_MS);
    CHECK_INT(focus_item(core), 8);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = row(core), .item = 8},
                                           .wheel_x = 1});
    int after_wheel = focus_item(core);
    advance(env, core, 2000);
    CHECK_INT(focus_item(core), after_wheel);
    test_env_free(env);
}

static void test_a_click_stops_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    move(core, 7, +1, 8);
    advance(env, core, BS_EDGE_DWELL_MS);
    CHECK_INT(focus_item(core), 8);
    /* A click with the pointer still in the zone (over nothing: Home does nothing with it). */
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_CLICK, .target = {.section = BS_TARGET_NONE, .item = -1}});
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    advance(env, core, 2000);
    CHECK_INT(focus_item(core), 8);
    test_env_free(env);
}

static void test_hover_marks_focus_as_the_pointers_and_a_key_clears_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(!model(core)->focus_by_pointer);
    move(core, 3, 0, -1);
    CHECK_INT(focus_item(core), 3);
    CHECK(model(core)->focus_by_pointer);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT});
    CHECK_INT(focus_item(core), 4);
    CHECK(!model(core)->focus_by_pointer);
    test_env_free(env);
}

static void test_a_zone_whose_row_is_gone_does_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_MOVED, .target = {.section = BS_TARGET_NONE},
                                           .edge = {.dir = 1, .section = 5, .item = 3}});
    advance(env, core, BS_EDGE_DWELL_MS + BS_EDGE_STEP_MS);
    CHECK_INT(focus_item(core), 0);
    CHECK(!model(core)->focus_by_pointer);
    test_env_free(env);
}

/* Coverage pass (2026-11-12), ticket 47: a click in a zone clicks the card
 * under it (the pointer's target), before the dwell and while stepping,
 * and the scroll stops. */
static void test_a_click_in_a_zone_clicks_the_card_under_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    move(core, 7, +1, 8);
    advance(env, core, BS_EDGE_DWELL_MS / 2); /* not scrolling yet */
    CHECK_INT(focus_item(core), 0);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_CLICK, .target = {.section = row(core), .item = 7}});
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_BACK});
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(focus_item(core), 7); /* back on the card clicked */
    advance(env, core, 3000); /* the zone's scroll ended with the click */
    CHECK_INT(focus_item(core), 7);
    test_env_free(env);
}

int main(void)
{
    RUN(test_a_pointer_crossing_a_zone_faster_than_the_dwell_does_not_scroll);
    RUN(test_resting_in_the_right_zone_scrolls_a_card_per_step_to_the_end);
    RUN(test_moving_within_a_zone_keeps_the_dwell_running);
    RUN(test_leaving_the_zone_stops_at_once);
    RUN(test_the_left_zone_scrolls_back);
    RUN(test_the_wheel_or_a_key_stops_it);
    RUN(test_a_click_stops_it);
    RUN(test_hover_marks_focus_as_the_pointers_and_a_key_clears_it);
    RUN(test_a_zone_whose_row_is_gone_does_nothing);
    RUN(test_a_click_in_a_zone_clicks_the_card_under_it);
    return test_report();
}
