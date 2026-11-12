/*
 * The pad and the mouse (ticket 23). The first half drives the pad half of
 * the Input Mapper from raw events: the fixed layout, the left stick's
 * thresholds, hysteresis and dominant axis, the triggers, a pad going away.
 * The second half goes through the core: pad holds repeat on the fake
 * Clock, A acts on press, LB/RB and LT/RT per screen, X in Search, the
 * Error page whatever [keys] says; and the mouse by hit-test result
 * (bs_core_on_mouse / bs_core_focus): hover, click, right-click, the back
 * button and the wheel.
 */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/pad_mapper.h"
#include "core/tunables.h"
#include "series_helpers.h"

#define FULL 32767

/* ---- Recording the pad mapper's intents --------------------------------------------- */

typedef struct rec {
    char *s;
} rec;

static void record(void *user, const bs_pad_intent *in)
{
    rec *r = user;
    char *one;
    switch (in->kind) {
    case BS_PAD_INTENT_HELD:
        one = bs_xasprintf("%s %s %s", in->source, bs_action_name(in->action), in->down ? "down" : "up");
        break;
    case BS_PAD_INTENT_TAP:
        one = bs_xasprintf("tap %s", bs_action_name(in->action));
        break;
    case BS_PAD_INTENT_LETTER_OR_CHAPTER:
        one = bs_xasprintf("step %d", in->step);
        break;
    default:
        one = bs_xstrdup("delete");
        break;
    }
    char *next = bs_xasprintf("%s%s%s", r->s ? r->s : "", r->s ? ", " : "", one);
    free(one);
    free(r->s);
    r->s = next;
}

/* What the events since the last call produced ("" for nothing). */
static const char *take(rec *r)
{
    static char buf[1024];
    snprintf(buf, sizeof buf, "%s", r->s ? r->s : "");
    free(r->s);
    r->s = NULL;
    return buf;
}

static void button(bs_pad_mapper *m, rec *r, int b, bool down)
{
    bs_pad_mapper_on_event(m, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 0, .control = b, .down = down}, record,
                           r);
}

static void axis(bs_pad_mapper *m, rec *r, int a, double fraction)
{
    bs_pad_mapper_on_event(m, &(bs_raw_pad){.kind = BS_RAW_PAD_AXIS, .pad = 0, .control = a, .value = (int)(fraction * FULL)},
                           record, r);
}

static void stick(bs_pad_mapper *m, rec *r, double x, double y)
{
    axis(m, r, BS_PAD_LEFT_X, x);
    axis(m, r, BS_PAD_LEFT_Y, y);
}

/* ---- The pad mapper ------------------------------------------------------------------- */

static void test_face_buttons_act_on_press_and_the_rest_do_nothing(void)
{
    bs_pad_mapper *m = bs_pad_mapper_new();
    rec r = {0};
    button(m, &r, BS_PAD_A, true);
    CHECK_STR(take(&r), "tap select"); /* on press: no long-press for the pad */
    button(m, &r, BS_PAD_A, false);
    CHECK_STR(take(&r), "");
    button(m, &r, BS_PAD_B, true);
    button(m, &r, BS_PAD_Y, true);
    button(m, &r, BS_PAD_START, true);
    button(m, &r, BS_PAD_X, true);
    CHECK_STR(take(&r), "tap back, tap menu, tap menu, delete");
    /* View is held: the Input Mapper searches on a short release, or shows
     * the keys when held (ticket 36) */
    button(m, &r, BS_PAD_VIEW, true);
    button(m, &r, BS_PAD_VIEW, false);
    CHECK_STR(take(&r), "pad0:view search down, pad0:view search up");
    button(m, &r, BS_PAD_GUIDE, true);
    button(m, &r, BS_PAD_L3, true);
    button(m, &r, BS_PAD_R3, true);
    button(m, &r, BS_PAD_OTHER, true);
    axis(m, &r, BS_PAD_RIGHT_X, 1.0);
    axis(m, &r, BS_PAD_RIGHT_Y, -1.0);
    CHECK_STR(take(&r), "");
    bs_pad_mapper_free(m);
}

static void test_dpad_and_shoulders_are_held_buttons(void)
{
    bs_pad_mapper *m = bs_pad_mapper_new();
    rec r = {0};
    button(m, &r, BS_PAD_DPAD_DOWN, true);
    button(m, &r, BS_PAD_DPAD_DOWN, true); /* a repeated edge says nothing new */
    button(m, &r, BS_PAD_DPAD_DOWN, false);
    CHECK_STR(take(&r), "pad0:dpad_down down down, pad0:dpad_down down up");
    button(m, &r, BS_PAD_LB, true);
    button(m, &r, BS_PAD_RB, true);
    button(m, &r, BS_PAD_LB, false);
    CHECK_STR(take(&r), "pad0:lb page_up down, pad0:rb page_down down, pad0:lb page_up up");
    bs_pad_mapper_free(m);
}

static void test_the_stick_presses_at_50_percent_and_releases_below_35(void)
{
    bs_pad_mapper *m = bs_pad_mapper_new();
    rec r = {0};
    stick(m, &r, 0.49, 0);
    CHECK_STR(take(&r), "");
    stick(m, &r, 0.50, 0);
    CHECK_STR(take(&r), "pad0:stick_right right down");
    stick(m, &r, 0.36, 0); /* between the marks: still held */
    stick(m, &r, 0.45, 0);
    CHECK_STR(take(&r), "");
    stick(m, &r, 0.34, 0);
    CHECK_STR(take(&r), "pad0:stick_right right up");
    stick(m, &r, 0.45, 0); /* back up, but under the press mark */
    CHECK_STR(take(&r), "");
    stick(m, &r, 0, -0.9);
    CHECK_STR(take(&r), "pad0:stick_up up down"); /* SDL's y is down-positive */
    stick(m, &r, 0, 0);
    stick(m, &r, 0, 0.9);
    CHECK_STR(take(&r), "pad0:stick_up up up, pad0:stick_down down down");
    bs_pad_mapper_free(m);
}

static void test_the_dominant_axis_wins_and_a_flip_releases_then_presses(void)
{
    bs_pad_mapper *m = bs_pad_mapper_new();
    rec r = {0};
    stick(m, &r, 0.6, 0.55); /* four-way: x is further */
    CHECK_STR(take(&r), "pad0:stick_right right down");
    stick(m, &r, 0.6, 0.65); /* just past the diagonal: no flicker */
    CHECK_STR(take(&r), "");
    axis(m, &r, BS_PAD_LEFT_Y, 0.75); /* clearly ahead now */
    CHECK_STR(take(&r), "pad0:stick_right right up, pad0:stick_down down down");
    stick(m, &r, 0.2, 0.9);
    CHECK_STR(take(&r), "");
    axis(m, &r, BS_PAD_LEFT_X, -0.95); /* swung round to the left */
    axis(m, &r, BS_PAD_LEFT_Y, 0.1);
    CHECK_STR(take(&r), "pad0:stick_down down up, pad0:stick_left left down");
    axis(m, &r, BS_PAD_LEFT_X, 0.9); /* snapped through to the other side */
    CHECK_STR(take(&r), "pad0:stick_left left up, pad0:stick_right right down");
    bs_pad_mapper_free(m);
}

static void test_triggers_step_once_per_pull(void)
{
    bs_pad_mapper *m = bs_pad_mapper_new();
    rec r = {0};
    axis(m, &r, BS_PAD_LT, 0.4);
    CHECK_STR(take(&r), "");
    axis(m, &r, BS_PAD_LT, 0.6);
    axis(m, &r, BS_PAD_LT, 1.0);
    axis(m, &r, BS_PAD_LT, 0.4); /* not let go yet */
    axis(m, &r, BS_PAD_LT, 0.6);
    CHECK_STR(take(&r), "step -1");
    axis(m, &r, BS_PAD_LT, 0.2);
    axis(m, &r, BS_PAD_LT, 0.7);
    axis(m, &r, BS_PAD_RT, 0.8);
    CHECK_STR(take(&r), "step -1, step 1");
    bs_pad_mapper_free(m);
}

static void test_a_pad_going_away_lets_go_of_what_it_held(void)
{
    bs_pad_mapper *m = bs_pad_mapper_new();
    rec r = {0};
    button(m, &r, BS_PAD_DPAD_LEFT, true);
    stick(m, &r, 0, -1.0);
    bs_pad_mapper_on_event(m, &(bs_raw_pad){.kind = BS_RAW_PAD_AXIS, .pad = 7, .control = BS_PAD_LEFT_X, .value = FULL},
                           record, &r);
    take(&r);
    bs_pad_mapper_on_event(m, &(bs_raw_pad){.kind = BS_RAW_PAD_REMOVED, .pad = 0}, record, &r);
    CHECK_STR(take(&r), "pad0:dpad_left left up, pad0:stick_up up up");
    bs_pad_mapper_on_event(m, &(bs_raw_pad){.kind = BS_RAW_PAD_REMOVED, .pad = 7}, record, &r);
    CHECK_STR(take(&r), "pad7:stick_right right up"); /* each pad on its own */
    bs_pad_mapper_on_event(m, &(bs_raw_pad){.kind = BS_RAW_PAD_REMOVED, .pad = 9}, record, &r);
    CHECK_STR(take(&r), "");
    bs_pad_mapper_free(m);
}

/* ---- Through the core ------------------------------------------------------------------- */

/* `count` Movies titled "<letter> Movie NNN", spread over A, C, F and M. */
static bs_core *start_with_movies(test_env *env, size_t count, const char *extra_config)
{
    char *toml = bs_xasprintf("%s%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config,
                              extra_config ? extra_config : "", env->share_dir);
    test_env_load_config(env, toml);
    free(toml);
    test_env_write(env, "share/x.mkv", "not really a video", 0644);
    static const char letters[] = "ACFM";
    fake_movie *movies = bs_xcalloc(count, sizeof *movies);
    char **titles = bs_xcalloc(count, sizeof *titles);
    for (size_t i = 0; i < count; i++) {
        titles[i] = bs_xasprintf("%c Movie %03zu", letters[i * 4 / count], i + 1);
        movies[i] = (fake_movie){.tmdb = 1000 + (long long)i, .title = titles[i], .year = 2000,
                                 .file = "/movies/x.mkv", .date_added = "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&env->http, movies, count);
    for (size_t i = 0; i < count; i++)
        free(titles[i]);
    free(titles);
    free(movies);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    return core;
}

static void pbutton(bs_core *core, int b, bool down)
{
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 3, .control = b, .down = down});
}
static void ptap(bs_core *core, int b)
{
    pbutton(core, b, true);
    pbutton(core, b, false);
}
static void paxis(bs_core *core, int a, double fraction)
{
    bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_AXIS, .pad = 3, .control = a, .value = (int)(fraction * FULL)});
}

static void advance(test_env *env, bs_core *core, int64_t ms)
{
    for (int64_t t = 0; t < ms; t += 10) {
        fake_clock_advance(&env->clock, 10);
        int64_t dl = bs_core_next_deadline_ms(core);
        if (dl >= 0 && env->clock.monotonic_ms >= dl)
            bs_core_tick(core);
    }
}

static int focus_item(bs_core *core) { return model(core)->focus.item; }
static const char *focused_title(bs_core *core)
{
    const bs_model_item *it = bs_model_focused(model(core));
    return it ? it->lines[0] : NULL;
}
static int section_index(bs_core *core, bs_section_kind kind)
{
    const bs_model_section *s = bs_model_find_section(model(core), kind);
    return s ? (int)(s - model(core)->sections) : -1;
}

static void test_a_held_dpad_and_the_stick_walk_the_grid_with_the_repeat(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 300, NULL);
    CHECK_INT(focus_item(core), 0);
    pbutton(core, BS_PAD_DPAD_DOWN, true);
    CHECK_INT(focus_item(core), BS_POSTER_GRID_COLUMNS);
    advance(env, core, 1400); /* 400 ms, then 8/s: 1 + 9 repeats */
    CHECK_INT(focus_item(core), 10 * BS_POSTER_GRID_COLUMNS);
    pbutton(core, BS_PAD_DPAD_DOWN, false);
    advance(env, core, 500);
    CHECK_INT(focus_item(core), 10 * BS_POSTER_GRID_COLUMNS);
    paxis(core, BS_PAD_LEFT_X, 0.8);
    CHECK_INT(focus_item(core), 10 * BS_POSTER_GRID_COLUMNS + 1);
    advance(env, core, 400 + 125 * 2 + 5);
    CHECK_INT(focus_item(core), 10 * BS_POSTER_GRID_COLUMNS + 4);
    paxis(core, BS_PAD_LEFT_X, 0.4); /* still held */
    advance(env, core, 125);
    CHECK_INT(focus_item(core), 10 * BS_POSTER_GRID_COLUMNS + 5);
    paxis(core, BS_PAD_LEFT_X, 0.1);
    advance(env, core, 1000);
    CHECK_INT(focus_item(core), 10 * BS_POSTER_GRID_COLUMNS + 5);
    test_env_free(env);
}

static void test_a_opens_the_title_on_press_and_b_comes_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 4, NULL);
    pbutton(core, BS_PAD_A, true);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page); /* no wait for the release */
    pbutton(core, BS_PAD_A, false);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    ptap(core, BS_PAD_Y);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    ptap(core, BS_PAD_B);
    ptap(core, BS_PAD_B);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    ptap(core, BS_PAD_START);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    ptap(core, BS_PAD_B);
    ptap(core, BS_PAD_VIEW);
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    test_env_free(env);
}

static void test_lb_rb_page_the_grid_by_a_screen(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 40, NULL); /* 6 rows, the last short */
    ptap(core, BS_PAD_DPAD_RIGHT);
    ptap(core, BS_PAD_RB);
    CHECK_INT(focus_item(core), 1 + BS_GRID_PAGE_ROWS * BS_POSTER_GRID_COLUMNS);
    ptap(core, BS_PAD_RB);
    ptap(core, BS_PAD_RB);
    CHECK_INT(focus_item(core), 5 * BS_POSTER_GRID_COLUMNS + 1); /* the last row, same column */
    ptap(core, BS_PAD_LB);
    CHECK_INT(focus_item(core), 3 * BS_POSTER_GRID_COLUMNS + 1);
    ptap(core, BS_PAD_LB);
    ptap(core, BS_PAD_LB);
    CHECK_INT(focus_item(core), 1); /* the top row */
    test_env_free(env);
}

static void test_lt_rt_jump_a_letter_in_the_grid(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 40, NULL); /* A 1-10, C 11-20, F 21-30, M 31-40 */
    CHECK_STR(focused_title(core), "A Movie 001");
    paxis(core, BS_PAD_RT, 1.0);
    CHECK_STR(focused_title(core), "C Movie 011");
    paxis(core, BS_PAD_RT, 0.4); /* not let go */
    paxis(core, BS_PAD_RT, 1.0);
    CHECK_STR(focused_title(core), "C Movie 011");
    paxis(core, BS_PAD_RT, 0);
    paxis(core, BS_PAD_RT, 1.0);
    paxis(core, BS_PAD_RT, 0);
    paxis(core, BS_PAD_RT, 1.0);
    CHECK_STR(focused_title(core), "M Movie 031");
    paxis(core, BS_PAD_RT, 0);
    paxis(core, BS_PAD_RT, 1.0); /* no letter after M */
    CHECK_STR(focused_title(core), "M Movie 031");
    paxis(core, BS_PAD_LT, 1.0);
    CHECK_STR(focused_title(core), "F Movie 021");
    /* Not on a page */
    ptap(core, BS_PAD_A);
    paxis(core, BS_PAD_LT, 0);
    paxis(core, BS_PAD_LT, 1.0);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

static void playing(test_env *env, bs_core *core)
{
    ptap(core, BS_PAD_A); /* the page */
    ptap(core, BS_PAD_A); /* Play */
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = 7200});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});
    const bs_player_chapter list[] = {{0, "Opening"}, {600, "Middle"}, {1800, NULL}};
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_CHAPTER_LIST, .chapters = list,
                                                     .chapter_count = 3});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = 1000});
    (void)env;
}

static void test_in_playback_lb_rb_seek_a_minute_and_lt_rt_change_chapter(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 4, NULL);
    playing(env, core);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    ptap(core, BS_PAD_RB);
    CHECK_STR(fake_player_last(&env->player, "seek"), "seek 1060 exact");
    ptap(core, BS_PAD_LB);
    CHECK_STR(fake_player_last(&env->player, "seek"), "seek 1000 exact");
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = 1000});
    advance(env, core, BS_SEEK_SETTLE_MS);
    paxis(core, BS_PAD_RT, 1.0);
    CHECK_STR(fake_player_last(&env->player, "seek"), "seek 1800 exact");
    paxis(core, BS_PAD_RT, 0);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = 1900});
    advance(env, core, BS_SEEK_SETTLE_MS);
    paxis(core, BS_PAD_LT, 1.0);
    CHECK_STR(fake_player_last(&env->player, "seek"), "seek 1800 exact");
    /* Holding RB scrubs (the fast scrub) and seeks once on release */
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = 1000});
    advance(env, core, BS_SEEK_SETTLE_MS);
    size_t before = fake_player_count(&env->player, "seek");
    pbutton(core, BS_PAD_RB, true);
    advance(env, core, BS_REPEAT_DELAY_MS + 10);
    CHECK(model(core)->playback.scrubbing);
    CHECK_INT(fake_player_count(&env->player, "seek"), before);
    pbutton(core, BS_PAD_RB, false);
    CHECK_INT(fake_player_count(&env->player, "seek"), before + 1);
    CHECK(!model(core)->playback.scrubbing);
    test_env_free(env);
}

static void test_x_deletes_in_search_and_nowhere_else(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 4, NULL);
    ptap(core, BS_PAD_X); /* the grid: nothing */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    ptap(core, BS_PAD_VIEW);
    bs_core_on_text(core, "mov");
    const bs_model_section *field = bs_model_find_section(model(core), BS_SECTION_ROW);
    CHECK_STR(field->items[0].lines[0], "mov");
    ptap(core, BS_PAD_X);
    field = bs_model_find_section(model(core), BS_SECTION_ROW);
    CHECK_STR(field->items[0].lines[0], "mo");
    ptap(core, BS_PAD_X);
    ptap(core, BS_PAD_X);
    ptap(core, BS_PAD_X); /* empty: X stays put (B would leave) */
    CHECK_INT(top_kind(core), BS_SCREEN_search);
    field = bs_model_find_section(model(core), BS_SECTION_ROW);
    CHECK(field->items[0].lines[0] == NULL);
    test_env_free(env);
}

static void test_lb_rb_switch_season_on_a_series_page(void)
{
    static const fake_episode eps[] = {
        {1, 1, 1101, "One", "2025-01-10T02:00:00Z", 11, NULL, 50},
        {2, 1, 1201, "Two", "2025-02-10T02:00:00Z", 21, NULL, 50},
        {3, 1, 1301, "Three", "2025-03-10T02:00:00Z", 31, NULL, 50},
    };
    static const fake_series series[] = {
        {.id = 1, .tvdb = 100, .title = "Seasons", .year = 2025, .episodes = eps, .episode_count = 3},
    };
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, "tvdb:100"));
    CHECK_STR(selected_tab(core), "Season 1");
    ptap(core, BS_PAD_RB);
    CHECK_STR(selected_tab(core), "Season 2");
    ptap(core, BS_PAD_RB);
    ptap(core, BS_PAD_RB); /* no wrapping */
    CHECK_STR(selected_tab(core), "Season 3");
    ptap(core, BS_PAD_LB);
    CHECK_STR(selected_tab(core), "Season 2");
    test_env_free(env);
}

static void test_the_error_page_takes_the_pad_whatever_keys_says(void)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("%s[keys]\nselect = []\nup = [\"F5\"]\nleft = [\"F6\"]\nright = [\"F7\"]\n",
                              test_minimal_config);
    test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
    free(toml);
    bs_core *core = test_env_launch(env);
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    const char *first = focused_title(core);
    char *was = first ? bs_xstrdup(first) : NULL;
    ptap(core, BS_PAD_DPAD_RIGHT);
    CHECK(focused_title(core) && was && strcmp(focused_title(core), was) != 0);
    ptap(core, BS_PAD_DPAD_LEFT);
    CHECK_STR(focused_title(core), was);
    free(was);
    ptap(core, BS_PAD_A); /* Try again */
    CHECK(model(core)->retry_requested);
    test_env_free(env);
}

/* ---- The mouse --------------------------------------------------------------------------- */

static void mouse(bs_core *core, bs_mouse_kind kind, int section, int item)
{
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = kind,
                                           .target = {.overlay = model(core)->overlay.active,
                                                      .section = section, .item = item}});
}

static void test_hover_moves_focus_to_what_is_under_the_pointer(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 40, NULL);
    int grid_s = section_index(core, BS_SECTION_GRID);
    mouse(core, BS_MOUSE_MOVED, grid_s, 9);
    CHECK_INT(focus_item(core), 9);
    mouse(core, BS_MOUSE_MOVED, BS_TARGET_NONE, 0); /* over nothing: focus stays */
    CHECK_INT(focus_item(core), 9);
    mouse(core, BS_MOUSE_MOVED, grid_s, 400); /* not an item (a stale rect) */
    CHECK_INT(focus_item(core), 9);
    int strip = section_index(core, BS_SECTION_LETTER_STRIP);
    mouse(core, BS_MOUSE_MOVED, strip, 3);
    CHECK_INT(model(core)->focus.section, strip);
    CHECK_INT(focus_item(core), 3);
    int header = section_index(core, BS_SECTION_BUTTONS);
    mouse(core, BS_MOUSE_MOVED, header, 1);
    CHECK_STR(focused_title(core), "Unwatched only");
    mouse(core, BS_MOUSE_MOVED, BS_TARGET_RAIL, BS_RAIL_SEARCH);
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_SEARCH);
    mouse(core, BS_MOUSE_MOVED, grid_s, 2);
    CHECK(!model(core)->rail.focused);
    CHECK_INT(focus_item(core), 2);
    test_env_free(env);
}

static void test_click_selects_what_is_under_the_pointer(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 40, NULL);
    mouse(core, BS_MOUSE_CLICK, BS_TARGET_NONE, 0); /* nothing under it */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    mouse(core, BS_MOUSE_CLICK, section_index(core, BS_SECTION_GRID), 12);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(bs_model_top(model(core))->subject.key, "tmdb:1012");
    /* the rail is clickable from a page too */
    mouse(core, BS_MOUSE_CLICK, BS_TARGET_RAIL, BS_RAIL_SERIES);
    CHECK_INT(top_kind(core), BS_SCREEN_series_grid);
    CHECK_INT(bs_core_model(core)->screen_count, 1);
    /* and the letter strip: a jump */
    mouse(core, BS_MOUSE_CLICK, BS_TARGET_RAIL, BS_RAIL_MOVIES);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    mouse(core, BS_MOUSE_CLICK, section_index(core, BS_SECTION_LETTER_STRIP), 'F' - 'A' + 1);
    CHECK_STR(focused_title(core), "F Movie 021");
    test_env_free(env);
}

static void test_right_click_opens_the_menu_and_the_back_button_goes_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 40, NULL);
    mouse(core, BS_MOUSE_RIGHT, section_index(core, BS_SECTION_GRID), 5);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    CHECK_INT(model(core)->content_screen, 0);
    /* the Menu's entries are clickable (the overlay's layer) */
    CHECK(model(core)->overlay.active);
    mouse(core, BS_MOUSE_MOVED, 0, 1);
    CHECK_INT(model(core)->overlay.focus.item, 1);
    mouse(core, BS_MOUSE_BACK, BS_TARGET_NONE, 0);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK_INT(focus_item(core), 5);
    /* a content target while an overlay is up is ignored */
    mouse(core, BS_MOUSE_RIGHT, BS_TARGET_NONE, 0);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_CLICK, .target = {.overlay = false, .section = 1, .item = 0}});
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    mouse(core, BS_MOUSE_BACK, BS_TARGET_NONE, 0);
    mouse(core, BS_MOUSE_CLICK, section_index(core, BS_SECTION_GRID), 0);
    mouse(core, BS_MOUSE_BACK, BS_TARGET_NONE, 0);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    test_env_free(env);
}

static void test_the_wheel_scrolls_the_grid_under_the_pointer(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 40, NULL);
    int grid_s = section_index(core, BS_SECTION_GRID);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = grid_s, .item = 3},
                                           .wheel_y = -2});
    CHECK_INT(focus_item(core), 2 * BS_POSTER_GRID_COLUMNS); /* from where focus was, two rows down */
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = grid_s, .item = 3},
                                           .wheel_y = 1});
    CHECK_INT(focus_item(core), BS_POSTER_GRID_COLUMNS);
    mouse(core, BS_MOUSE_MOVED, BS_TARGET_NONE, 0); /* the pointer moves off: a new gesture */
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = BS_TARGET_NONE},
                                           .wheel_y = -1});
    CHECK_INT(focus_item(core), BS_POSTER_GRID_COLUMNS); /* over nothing */
    /* over the strip while focus is in the grid: focus goes there first */
    int strip = section_index(core, BS_SECTION_LETTER_STRIP);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = strip, .item = 5},
                                           .wheel_y = -1});
    CHECK_INT(model(core)->focus.section, strip);
    CHECK_INT(focus_item(core), 6);
    test_env_free(env);
}

static void test_the_wheel_moves_along_a_row_and_season_tabs(void)
{
    static const fake_episode eps[] = {
        {1, 1, 1101, "One", "2025-01-10T02:00:00Z", 11, NULL, 50},
        {2, 1, 1201, "Two", "2025-02-10T02:00:00Z", 21, NULL, 50},
    };
    static const fake_series series[] = {
        {.id = 1, .tvdb = 100, .title = "Seasons", .year = 2025, .episodes = eps, .episode_count = 2},
    };
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, "tvdb:100"));
    int tabs = section_index(core, BS_SECTION_TABS);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = tabs, .item = 0},
                                           .wheel_y = -1});
    CHECK_STR(selected_tab(core), "Season 2"); /* down the wheel = along the tabs */
    int rows = section_index(core, BS_SECTION_EPISODE_LIST);
    mouse(core, BS_MOUSE_MOVED, rows, 0);
    CHECK_INT(model(core)->focus.section, rows);
    mouse(core, BS_MOUSE_MOVED, section_index(core, BS_SECTION_TABS), 0);
    CHECK_STR(selected_tab(core), "Season 1");
    test_env_free(env);
}

/* ---- The wheel both ways (Windows ticket 46) ---------------------------------------- */

static void wheel_at(bs_core *core, int section, int item, float dy)
{
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = section, .item = item},
                                           .wheel_y = dy});
}

/* Where focus is: "section:item", or "rail". */
static const char *where(bs_core *core)
{
    static char buf[32];
    const bs_screen_model *m = model(core);
    if (m->rail.focused)
        return "rail";
    snprintf(buf, sizeof buf, "%d:%d", m->focus.section, m->focus.item);
    return buf;
}

/* With the pointer still over (section, item): `down` notches down the
 * wheel, then as many up. Checks each notch up comes back to where the
 * notch before it was, in order, back to the start, and that one more up
 * stays there (the wheel stops at the first row, in what it scrolls).
 * Returns the stops on the way down, "a > b > ...". */
static const char *down_and_back(bs_core *core, int section, int item, int down)
{
    static char path[512];
    char stops[16][32];
    snprintf(stops[0], sizeof stops[0], "%s", where(core));
    snprintf(path, sizeof path, "%s", stops[0]);
    for (int i = 1; i <= down; i++) {
        wheel_at(core, section, item, -1);
        snprintf(stops[i], sizeof stops[i], "%s", where(core));
        size_t len = strlen(path);
        snprintf(path + len, sizeof path - len, " > %s", stops[i]);
    }
    for (int i = down - 1; i >= 0; i--) {
        wheel_at(core, section, item, 1);
        CHECK_STR(where(core), stops[i]);
    }
    wheel_at(core, section, item, 1);
    CHECK_STR(where(core), stops[0]);
    return path;
}

static void test_the_wheel_goes_back_up_the_grid_as_it_came_down(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 40, NULL);
    int g = section_index(core, BS_SECTION_GRID);
    mouse(core, BS_MOUSE_MOVED, g, 3);
    char want[128];
    snprintf(want, sizeof want, "%d:3 > %d:10 > %d:17 > %d:24", g, g, g, g);
    CHECK_STR(down_and_back(core, g, 3, 3), want);
    /* the top row is the top: not on into the sort/filter header, so down comes straight back */
    wheel_at(core, g, 3, -1);
    CHECK_INT(model(core)->focus.section, g);
    CHECK_INT(focus_item(core), 10);
    /* and the last row is the bottom */
    wheel_at(core, g, 3, -10);
    CHECK_INT(model(core)->focus.section, g);
    CHECK_INT(focus_item(core), 38);
    wheel_at(core, g, 3, -1);
    CHECK_INT(focus_item(core), 38);
    wheel_at(core, g, 3, 1);
    CHECK_INT(focus_item(core), 31);
    test_env_free(env);
}

static void test_the_wheel_goes_back_up_the_episodes_as_it_came_down(void)
{
    static const fake_episode eps[] = {
        {1, 1, 1101, "One", "2025-01-10T02:00:00Z", 11, NULL, 50},
        {1, 2, 1102, "Two", "2025-01-17T02:00:00Z", 12, NULL, 50},
        {1, 3, 1103, "Three", "2025-01-24T02:00:00Z", 13, NULL, 50},
        {1, 4, 1104, "Four", "2025-01-31T02:00:00Z", 14, NULL, 50},
        {2, 1, 1201, "Five", "2025-02-10T02:00:00Z", 21, NULL, 50},
    };
    static const fake_series series[] = {
        {.id = 1, .tvdb = 100, .title = "Seasons", .year = 2025, .episodes = eps, .episode_count = 5},
    };
    test_env *env = test_env_new();
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, "tvdb:100"));
    int list = section_index(core, BS_SECTION_EPISODE_LIST);
    mouse(core, BS_MOUSE_MOVED, list, 0);
    char want[128];
    snprintf(want, sizeof want, "%d:0 > %d:1 > %d:2 > %d:3", list, list, list, list);
    /* the pointer over the second Episode; the list scrolls under it */
    CHECK_STR(down_and_back(core, list, 1, 3), want);
    /* up from the first Episode stayed off the Season tabs: down comes straight back */
    CHECK_STR(selected_tab(core), "Season 1");
    wheel_at(core, list, 1, -1);
    CHECK_INT(model(core)->focus.section, list);
    CHECK_INT(focus_item(core), 1);
    /* the last Episode is the bottom */
    wheel_at(core, list, 1, -3);
    CHECK_INT(focus_item(core), 3);
    wheel_at(core, list, 1, -1);
    CHECK_INT(model(core)->focus.section, list);
    CHECK_INT(focus_item(core), 3);
    wheel_at(core, list, 1, 1);
    CHECK_INT(focus_item(core), 2);
    test_env_free(env);
}

static void test_the_wheel_goes_back_up_the_search_results_as_it_came_down(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20, NULL);
    ptap(core, BS_PAD_VIEW);
    bs_core_on_text(core, "movie");
    int results = section_index(core, BS_SECTION_GRID);
    CHECK_INT((int)model(core)->sections[results].item_count, 20);
    mouse(core, BS_MOUSE_MOVED, results, 1);
    char want[128];
    snprintf(want, sizeof want, "%d:1 > %d:5 > %d:9", results, results, results);
    CHECK_STR(down_and_back(core, results, 1, 2), want);
    /* up from the top row stayed off the keyboard */
    wheel_at(core, results, 1, -1);
    CHECK_INT(model(core)->focus.section, results);
    CHECK_INT(focus_item(core), 5);
    test_env_free(env);
}

/* Smooth wheels and touchpads send fractions of a notch: they add up to
 * whole steps either way, turning back starts afresh, and a pointer that
 * moves starts a new gesture. */
static void test_fractions_of_a_notch_add_up_to_whole_steps_both_ways(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 70, NULL);
    const int c = BS_POSTER_GRID_COLUMNS;
    int g = section_index(core, BS_SECTION_GRID);
    mouse(core, BS_MOUSE_MOVED, g, 0);
    for (int i = 0; i < 3; i++) {
        wheel_at(core, g, 0, -0.25f);
        CHECK_INT(focus_item(core), 0);
    }
    wheel_at(core, g, 0, -0.25f);
    CHECK_INT(focus_item(core), c); /* four quarters down: a row */
    for (int i = 0; i < 3; i++) {
        wheel_at(core, g, 0, 0.25f);
        CHECK_INT(focus_item(core), c);
    }
    wheel_at(core, g, 0, 0.25f);
    CHECK_INT(focus_item(core), 0); /* and four up: back */
    wheel_at(core, g, 0, -0.7f);
    wheel_at(core, g, 0, -0.3f);
    CHECK_INT(focus_item(core), c);
    /* turning back drops what was owed the other way */
    wheel_at(core, g, 0, -0.75f);
    wheel_at(core, g, 0, 0.5f);
    CHECK_INT(focus_item(core), c);
    wheel_at(core, g, 0, 0.5f);
    CHECK_INT(focus_item(core), 0);
    /* a flick: whole steps now, the rest carried */
    wheel_at(core, g, 0, -2.5f);
    CHECK_INT(focus_item(core), 2 * c);
    wheel_at(core, g, 0, -0.5f);
    CHECK_INT(focus_item(core), 3 * c);
    /* tenths of a notch, as a precision touchpad sends them */
    for (int i = 0; i < 9; i++)
        wheel_at(core, g, 0, 0.1f);
    CHECK_INT(focus_item(core), 3 * c);
    wheel_at(core, g, 0, 0.1f);
    CHECK_INT(focus_item(core), 2 * c);
    /* the pointer moving starts afresh */
    wheel_at(core, g, 0, -0.75f);
    mouse(core, BS_MOUSE_MOVED, g, 2 * c);
    wheel_at(core, g, 2 * c, -0.5f);
    CHECK_INT(focus_item(core), 2 * c);
    wheel_at(core, g, 2 * c, -0.5f);
    CHECK_INT(focus_item(core), 3 * c);
    test_env_free(env);
}

static void test_the_error_page_buttons_are_clickable(void)
{
    test_env *env = test_env_new();
    bs_core *core = test_env_launch(env); /* first launch: needs setting up */
    CHECK_INT(top_kind(core), BS_SCREEN_error_page);
    int buttons = section_index(core, BS_SECTION_BUTTONS);
    mouse(core, BS_MOUSE_CLICK, buttons, 0);
    CHECK(model(core)->retry_requested);
    test_env_free(env);
}

static void test_in_playback_a_click_on_the_film_pauses_and_the_overlay_buttons_take_hover(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 4, NULL);
    playing(env, core);
    mouse(core, BS_MOUSE_CLICK, BS_TARGET_NONE, 0);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    int buttons = section_index(core, BS_SECTION_BUTTONS);
    mouse(core, BS_MOUSE_MOVED, buttons, 2);
    CHECK_STR(focused_title(core), "Subtitles");
    mouse(core, BS_MOUSE_CLICK, buttons, 0);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

/* Coverage pass (2026-11-12), ticket 46: a flung wheel (a free-spin wheel,
 * a touchpad flick) moves at most ten rows an event, both ways, and the
 * excess isn't carried into the next notch. */
static void test_a_flung_wheel_moves_at_most_ten_rows_an_event(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 300, NULL);
    const int c = BS_POSTER_GRID_COLUMNS;
    int g = section_index(core, BS_SECTION_GRID);
    mouse(core, BS_MOUSE_MOVED, g, 0);
    wheel_at(core, g, 0, -25.0f);
    CHECK_INT(focus_item(core), 10 * c);
    wheel_at(core, g, 0, -1.0f); /* the 15 over the cap were dropped */
    CHECK_INT(focus_item(core), 11 * c);
    wheel_at(core, g, 0, 40.0f);
    CHECK_INT(focus_item(core), 1 * c);
    wheel_at(core, g, 0, 1.0f);
    CHECK_INT(focus_item(core), 0);
    test_env_free(env);
}

int main(void)
{
    RUN(test_face_buttons_act_on_press_and_the_rest_do_nothing);
    RUN(test_dpad_and_shoulders_are_held_buttons);
    RUN(test_the_stick_presses_at_50_percent_and_releases_below_35);
    RUN(test_the_dominant_axis_wins_and_a_flip_releases_then_presses);
    RUN(test_triggers_step_once_per_pull);
    RUN(test_a_pad_going_away_lets_go_of_what_it_held);
    RUN(test_a_held_dpad_and_the_stick_walk_the_grid_with_the_repeat);
    RUN(test_a_opens_the_title_on_press_and_b_comes_back);
    RUN(test_lb_rb_page_the_grid_by_a_screen);
    RUN(test_lt_rt_jump_a_letter_in_the_grid);
    RUN(test_in_playback_lb_rb_seek_a_minute_and_lt_rt_change_chapter);
    RUN(test_x_deletes_in_search_and_nowhere_else);
    RUN(test_lb_rb_switch_season_on_a_series_page);
    RUN(test_the_error_page_takes_the_pad_whatever_keys_says);
    RUN(test_hover_moves_focus_to_what_is_under_the_pointer);
    RUN(test_click_selects_what_is_under_the_pointer);
    RUN(test_right_click_opens_the_menu_and_the_back_button_goes_back);
    RUN(test_the_wheel_scrolls_the_grid_under_the_pointer);
    RUN(test_the_wheel_moves_along_a_row_and_season_tabs);
    RUN(test_the_wheel_goes_back_up_the_grid_as_it_came_down);
    RUN(test_the_wheel_goes_back_up_the_episodes_as_it_came_down);
    RUN(test_the_wheel_goes_back_up_the_search_results_as_it_came_down);
    RUN(test_fractions_of_a_notch_add_up_to_whole_steps_both_ways);
    RUN(test_a_flung_wheel_moves_at_most_ten_rows_an_event);
    RUN(test_the_error_page_buttons_are_clickable);
    RUN(test_in_playback_a_click_on_the_film_pauses_and_the_overlay_buttons_take_hover);
    return test_report();
}
