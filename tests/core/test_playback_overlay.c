/* The Playback Overlay and seeking (ticket 12): the overlay's input rules
 * hidden and shown, its 4 s hide while playing, ±10 s seeks with the mini
 * progress bar, hold-to-scrub with acceleration, release and Back cancel,
 * the Shift, LB/RB and FF/RW variants, chapters, the burn-in dim and stop,
 * and press/release routing. Actions (presses and releases), scripted
 * Player events and Clock advances in; the Player's commands, the Screen
 * Model and state.db out. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/log.h"
#include "core/tunables.h"
#include "harness.h"

#define MIN_MS 60000LL
#define FILM_S 7200.0 /* a 2 h film: 1% = 72 s, 5% = 360 s */

/* ---- Driving it ------------------------------------------------------------ */

static void load_config(test_env *env)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config,
                              env->share_dir);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
}

static bs_core *start(test_env *env)
{
    load_config(env);
    test_env_write(env, "share/m01.mkv", "not really a video", 0644);
    test_env_write(env, "share/m02.mkv", "not really a video", 0644);
    fake_movie movies[] = {
        {.tmdb = 1001, .title = "Movie 01", .year = 2000, .file = "/movies/m01.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 1002, .title = "Movie 02", .year = 2000, .file = "/movies/m02.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = test_env_start(env);
    bs_core_tick(core); /* the startup sync */
    return core;
}

static void send(bs_core *core, bs_action action, bs_action_phase phase)
{
    bs_core_on_action(core, &(bs_action_event){.action = action, .phase = phase});
}
static void down(bs_core *core, bs_action action) { send(core, action, BS_ACTION_PRESS); }
static void up(bs_core *core, bs_action action) { send(core, action, BS_ACTION_RELEASE); }
/* A press and its release straight after: a tap. */
static void tap(bs_core *core, bs_action action)
{
    down(core, action);
    up(core, action);
}

static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static const bs_model_playback *pb(bs_core *core) { return &bs_core_model(core)->playback; }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

static void event(bs_core *core, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number});
}

static void play_to(bs_core *core, double s) { event(core, BS_PLAYER_TIME_POS, s); }

/* Moves the Clock on by `ms`, ticking the core at each deadline on the way
 * (as the loop would). */
static void advance(test_env *env, int64_t ms)
{
    int64_t end = env->clock.monotonic_ms + ms;
    for (int guard = 0; guard < 100000; guard++) {
        int64_t due = bs_core_next_deadline_ms(env->core);
        if (due < 0 || due > end)
            break;
        if (due > env->clock.monotonic_ms)
            fake_clock_advance(&env->clock, due - env->clock.monotonic_ms);
        bs_core_tick(env->core);
    }
    if (end > env->clock.monotonic_ms)
        fake_clock_advance(&env->clock, end - env->clock.monotonic_ms);
}

/* From the grid: the first Movie's page, Play, the first frame, and on to
 * `s` seconds of a FILM_S film. */
static void playing_at(test_env *env, double s)
{
    tap(env->core, BS_ACTION_SELECT); /* the page */
    tap(env->core, BS_ACTION_SELECT); /* Play */
    event(env->core, BS_PLAYER_DURATION, FILM_S);
    event(env->core, BS_PLAYER_LOADED, 1080);
    play_to(env->core, s);
}

static size_t seeks(test_env *env) { return fake_player_count(&env->player, "seek"); }
static const char *last_seek(test_env *env) { return fake_player_last(&env->player, "seek"); }

static const bs_model_section *buttons(bs_core *core) { return bs_model_find_section(model(core), BS_SECTION_BUTTONS); }
static const char *focused_button(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(model(core));
    return item ? item->lines[0] : NULL;
}

/* ---- The overlay -------------------------------------------------------------- */

static void test_the_overlay_starts_hidden(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK(!pb(core)->overlay);
    CHECK(!pb(core)->mini_bar);
    CHECK(buttons(core) == NULL);
    test_env_free(env);
}

static void test_ok_pauses_and_shows_the_overlay_on_the_bar(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    tap(core, BS_ACTION_SELECT);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    CHECK(pb(core)->overlay);
    CHECK(pb(core)->bar_focused);
    CHECK(bs_model_focused(model(core)) == NULL);
    const bs_model_section *b = buttons(core);
    CHECK(b != NULL);
    if (b) {
        CHECK_INT(b->item_count, 3); /* a Movie: no Next Episode */
        CHECK_STR(b->items[0].lines[0], "Play");
        CHECK(b->items[0].primary);
        CHECK_STR(b->items[1].lines[0], "Audio");
        CHECK(!b->items[1].primary);
        CHECK_STR(b->items[2].lines[0], "Subtitles");
    }
    CHECK_STR(pb(core)->title, "Movie 01");
    test_env_free(env);
}

static void test_ok_while_paused_resumes_and_hides_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    tap(core, BS_ACTION_SELECT);
    tap(core, BS_ACTION_SELECT);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause no");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK(!pb(core)->overlay);
    test_env_free(env);
}

static void test_the_overlay_stays_while_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    tap(core, BS_ACTION_PLAY_PAUSE);
    advance(env, 4 * MIN_MS);
    CHECK(pb(core)->overlay);
    test_env_free(env);
}

static void test_up_and_down_show_it_on_the_buttons_and_it_hides_after_4_s(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    tap(core, BS_ACTION_UP);
    CHECK(pb(core)->overlay);
    CHECK(!pb(core)->bar_focused);
    CHECK_STR(focused_button(core), "Pause");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    advance(env, BS_OVERLAY_HIDE_MS - 1);
    CHECK(pb(core)->overlay);
    advance(env, 1);
    CHECK(!pb(core)->overlay);
    CHECK(buttons(core) == NULL);

    tap(core, BS_ACTION_DOWN);
    CHECK(pb(core)->overlay);
    CHECK_STR(focused_button(core), "Pause");
    advance(env, 3000);
    tap(core, BS_ACTION_RIGHT); /* input keeps it up */
    advance(env, 3000);
    CHECK(pb(core)->overlay);
    advance(env, 1000);
    CHECK(!pb(core)->overlay);
    test_env_free(env);
}

static void test_on_the_buttons_left_and_right_move_focus_without_wrapping(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_LEFT);
    CHECK_STR(focused_button(core), "Pause");
    tap(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_button(core), "Audio");
    tap(core, BS_ACTION_RIGHT);
    tap(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_button(core), "Subtitles");
    CHECK_INT(seeks(env), 0); /* they move focus, not the film */
    tap(core, BS_ACTION_SELECT); /* Subtitles: the picker is ticket 13 */
    CHECK_INT(fake_player_count(&env->player, "pause"), 1); /* only the unpause at the start */
    CHECK(pb(core)->overlay);
    tap(core, BS_ACTION_UP); /* up to the bar */
    CHECK(pb(core)->bar_focused);
    tap(core, BS_ACTION_RIGHT); /* which seeks */
    CHECK_INT(seeks(env), 1);
    tap(core, BS_ACTION_DOWN);
    CHECK_STR(focused_button(core), "Pause");
    tap(core, BS_ACTION_SELECT); /* Play/Pause */
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    CHECK(pb(core)->overlay);
    CHECK_STR(focused_button(core), "Play");
    test_env_free(env);
}

static void test_back_hides_the_overlay_and_back_again_stops(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    tap(core, BS_ACTION_SELECT); /* pause: overlay up */
    tap(core, BS_ACTION_BACK);
    CHECK(!pb(core)->overlay);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(fake_player_count(&env->player, "stop"), 0);
    tap(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(fake_player_last(&env->player, ""), "stop");
    test_env_free(env);
}

static void test_ends_at_is_now_plus_the_time_left_and_moves_on_while_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 1200);
    int64_t wall = env->clock.wall_ms;
    CHECK_INT(pb(core)->ends_at_wall_ms, wall + (7200 - 1200) * 1000LL);
    tap(core, BS_ACTION_SELECT); /* paused */
    advance(env, 3 * MIN_MS);
    CHECK_INT(pb(core)->ends_at_wall_ms, wall + 3 * MIN_MS + (7200 - 1200) * 1000LL);
    test_env_free(env);
}

/* ---- Seeking ----------------------------------------------------------------- */

static void test_left_and_right_seek_10_s_exactly_with_the_mini_bar(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    down(core, BS_ACTION_RIGHT);
    CHECK_INT(seeks(env), 0); /* a tap seeks as the key comes up */
    up(core, BS_ACTION_RIGHT);
    CHECK_STR(last_seek(env), "seek 410 exact");
    CHECK(!pb(core)->overlay);
    CHECK(pb(core)->mini_bar);
    CHECK_INT(pb(core)->position_ms, 410000); /* the target, before mpv catches up */
    play_to(core, 410);
    tap(core, BS_ACTION_LEFT);
    CHECK_STR(last_seek(env), "seek 400 exact");
    advance(env, BS_MINI_BAR_MS - 1);
    CHECK(pb(core)->mini_bar);
    advance(env, 1);
    CHECK(!pb(core)->mini_bar);
    CHECK_INT(seeks(env), 2);
    test_env_free(env);
}

static void test_quick_taps_add_up(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    tap(core, BS_ACTION_RIGHT);
    tap(core, BS_ACTION_RIGHT);
    tap(core, BS_ACTION_RIGHT); /* mpv hasn't reported a new time-pos yet */
    CHECK_STR(last_seek(env), "seek 430 exact");
    tap(core, BS_ACTION_SEEK_BACK); /* the media key does the same */
    CHECK_STR(last_seek(env), "seek 420 exact");
    tap(core, BS_ACTION_SEEK_FORWARD);
    CHECK_STR(last_seek(env), "seek 430 exact");
    test_env_free(env);
}

static void test_seeks_stop_at_the_ends(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 4);
    tap(core, BS_ACTION_LEFT);
    CHECK_STR(last_seek(env), "seek 0 exact");
    advance(env, BS_SEEK_SETTLE_MS);
    play_to(core, 7195);
    tap(core, BS_ACTION_RIGHT);
    CHECK_STR(last_seek(env), "seek 7199 exact"); /* not into the end of the file */
    test_env_free(env);
}

static void test_seeking_works_while_paused_and_keeps_it_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    tap(core, BS_ACTION_SELECT); /* paused, overlay on the bar */
    tap(core, BS_ACTION_RIGHT);
    CHECK_STR(last_seek(env), "seek 410 exact");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    CHECK(pb(core)->overlay);
    CHECK(!pb(core)->mini_bar); /* the overlay's own bar shows it */
    test_env_free(env);
}

static void test_nothing_seeks_while_starting(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    tap(core, BS_ACTION_SELECT);
    tap(core, BS_ACTION_SELECT); /* Play: loading, no first frame yet */
    down(core, BS_ACTION_RIGHT);
    advance(env, 1000);
    up(core, BS_ACTION_RIGHT);
    tap(core, BS_ACTION_UP);
    CHECK_INT(seeks(env), 0);
    CHECK(!pb(core)->overlay);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    test_env_free(env);
}

/* ---- Scrubbing --------------------------------------------------------------- */

static void test_holding_right_scrubs_a_preview_that_accelerates_to_1_percent(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    down(core, BS_ACTION_RIGHT);
    advance(env, BS_REPEAT_DELAY_MS - 1);
    CHECK(!pb(core)->scrubbing);
    CHECK_INT(pb(core)->preview_ms, -1);
    advance(env, 1);
    CHECK(pb(core)->scrubbing);
    CHECK(pb(core)->mini_bar); /* the marker shows on the mini bar */
    CHECK_INT(pb(core)->preview_ms, 410000); /* the first step is 10 s */
    int64_t last = pb(core)->preview_ms, last_step = 10000;
    bool grew = true;
    for (int i = 0; i < 30; i++) {
        advance(env, 1000 / BS_REPEAT_RATE_HZ);
        int64_t step = pb(core)->preview_ms - last;
        if (step < last_step)
            grew = false;
        last_step = step;
        last = pb(core)->preview_ms;
    }
    CHECK(grew);
    CHECK_INT(last_step, 72000); /* ~1% of the runtime */
    CHECK_INT(seeks(env), 0);    /* only the marker moved */
    CHECK_INT(pb(core)->position_ms, 400000);
    up(core, BS_ACTION_RIGHT);
    CHECK_INT(seeks(env), 1);
    char *expected = bs_xasprintf("seek %g exact", (double)last / 1000.0);
    CHECK_STR(last_seek(env), expected);
    free(expected);
    CHECK(!pb(core)->scrubbing);
    CHECK_INT(pb(core)->preview_ms, -1);
    test_env_free(env);
}

static void test_holding_left_scrubs_back_and_stops_at_the_start(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 30);
    down(core, BS_ACTION_LEFT);
    advance(env, BS_REPEAT_DELAY_MS);
    CHECK_INT(pb(core)->preview_ms, 20000);
    advance(env, 2000);
    CHECK_INT(pb(core)->preview_ms, 0);
    CHECK_INT(bs_core_next_deadline_ms(core) < 0 || bs_core_next_deadline_ms(core) > env->clock.monotonic_ms + 1000,
              1); /* no steps left to take */
    up(core, BS_ACTION_LEFT);
    CHECK_STR(last_seek(env), "seek 0 exact");
    test_env_free(env);
}

static void test_back_cancels_a_scrub_without_stopping(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    down(core, BS_ACTION_RIGHT);
    advance(env, 1000);
    CHECK(pb(core)->scrubbing);
    tap(core, BS_ACTION_BACK);
    CHECK(!pb(core)->scrubbing);
    CHECK(!pb(core)->mini_bar);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    up(core, BS_ACTION_RIGHT); /* the key coming up afterwards seeks nothing */
    CHECK_INT(seeks(env), 0);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_a_scrub_on_the_overlay_bar_keeps_the_overlay_up(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    tap(core, BS_ACTION_UP);
    tap(core, BS_ACTION_UP); /* the bar */
    down(core, BS_ACTION_LEFT);
    advance(env, 6000); /* longer than the hide delay */
    CHECK(pb(core)->overlay);
    CHECK(pb(core)->scrubbing);
    CHECK(!pb(core)->mini_bar);
    up(core, BS_ACTION_LEFT);
    CHECK_INT(seeks(env), 1);
    advance(env, BS_OVERLAY_HIDE_MS);
    CHECK(!pb(core)->overlay);
    test_env_free(env);
}

static void test_another_key_during_a_tap_seeks_the_tap_first(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    down(core, BS_ACTION_RIGHT);
    tap(core, BS_ACTION_UP); /* before Right comes up */
    CHECK_STR(last_seek(env), "seek 410 exact");
    CHECK(pb(core)->overlay);
    up(core, BS_ACTION_RIGHT);
    CHECK_INT(seeks(env), 1);
    test_env_free(env);
}

/* Windows ticket 34: F during playback toggles the window and touches
 * nothing in the film (no overlay, no seek). */
static void test_toggle_fullscreen_works_during_playback(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    tap(core, BS_ACTION_TOGGLE_FULLSCREEN);
    CHECK_INT(bs_core_model(core)->fullscreen_toggles, 1);
    CHECK(!pb(core)->overlay);
    CHECK_INT(seeks(env), 0);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_playback);
    test_env_free(env);
}

/* Windows ticket 36: the keys overlay over a film. Nothing reaches the
 * film while it is up, and Back closes it without stopping or showing the
 * Playback Overlay, its release included (the playback screen takes
 * releases). */
static void test_the_keys_overlay_over_a_film_takes_the_keys(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    tap(core, BS_ACTION_SHOW_HELP);
    CHECK(bs_core_model(core)->help.active);
    CHECK(bs_core_model(core)->help.groups[BS_HELP_PLAYBACK].current);
    tap(core, BS_ACTION_RIGHT);
    tap(core, BS_ACTION_SELECT);
    tap(core, BS_ACTION_PAGE_DOWN);
    CHECK_INT(seeks(env), 0);
    CHECK(!pb(core)->overlay);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    tap(core, BS_ACTION_BACK);
    CHECK(!bs_core_model(core)->help.active);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_playback);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK(!pb(core)->overlay);
    tap(core, BS_ACTION_RIGHT); /* the film has the keys again */
    CHECK_INT(seeks(env), 1);
    test_env_free(env);
}

/* ---- Shift, LB/RB, FF/RW --------------------------------------------------- */

static void test_shift_tap_seeks_60_s_and_letting_go_of_shift_goes_back_to_10(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    down(core, BS_ACTION_FAST_MODIFIER);
    tap(core, BS_ACTION_RIGHT);
    CHECK_STR(last_seek(env), "seek 460 exact");
    tap(core, BS_ACTION_LEFT);
    CHECK_STR(last_seek(env), "seek 400 exact");
    up(core, BS_ACTION_FAST_MODIFIER);
    tap(core, BS_ACTION_LEFT);
    CHECK_STR(last_seek(env), "seek 390 exact");
    test_env_free(env);
}

static void test_shift_hold_scrubs_5_percent_a_step(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    down(core, BS_ACTION_FAST_MODIFIER);
    down(core, BS_ACTION_RIGHT);
    advance(env, BS_REPEAT_DELAY_MS);
    CHECK_INT(pb(core)->preview_ms, 760000);
    advance(env, 1000 / BS_REPEAT_RATE_HZ);
    CHECK_INT(pb(core)->preview_ms, 1120000);
    up(core, BS_ACTION_RIGHT);
    CHECK_STR(last_seek(env), "seek 1120 exact");
    test_env_free(env);
}

static void test_lb_rb_and_ff_rw_take_60_s_taps_and_fast_scrubs(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 1000);
    tap(core, BS_ACTION_PAGE_DOWN); /* pad RB */
    CHECK_STR(last_seek(env), "seek 1060 exact");
    tap(core, BS_ACTION_PAGE_UP); /* LB */
    CHECK_STR(last_seek(env), "seek 1000 exact");
    tap(core, BS_ACTION_FAST_FORWARD);
    CHECK_STR(last_seek(env), "seek 1060 exact");
    tap(core, BS_ACTION_REWIND);
    CHECK_STR(last_seek(env), "seek 1000 exact");
    play_to(core, 1000);
    advance(env, BS_SEEK_SETTLE_MS);
    down(core, BS_ACTION_REWIND);
    advance(env, BS_REPEAT_DELAY_MS);
    CHECK_INT(pb(core)->preview_ms, 640000); /* 5% back */
    up(core, BS_ACTION_REWIND);
    down(core, BS_ACTION_PAGE_DOWN);
    advance(env, BS_REPEAT_DELAY_MS);
    CHECK_INT(pb(core)->preview_ms, 1000000); /* from the 640 s seek, 5% on */
    up(core, BS_ACTION_PAGE_DOWN);
    CHECK_STR(last_seek(env), "seek 1000 exact");
    test_env_free(env);
}

/* ---- Chapters ---------------------------------------------------------------- */

static void chapters(bs_core *core)
{
    const bs_player_chapter list[] = {{0, "Opening"}, {600, "Middle"}, {1800, NULL}, {6900, "End Credits"}};
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_CHAPTER_LIST, .chapters = list,
                                                     .chapter_count = 4});
}

static void test_chapters_are_on_the_bar(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    tap(core, BS_ACTION_SELECT);
    tap(core, BS_ACTION_SELECT);
    chapters(core); /* mpv sends them before the first frame */
    event(core, BS_PLAYER_DURATION, FILM_S);
    event(core, BS_PLAYER_LOADED, 1080);
    CHECK_INT(pb(core)->chapter_count, 4);
    if (pb(core)->chapter_count == 4) {
        CHECK_INT(pb(core)->chapter_ms[0], 0);
        CHECK_INT(pb(core)->chapter_ms[1], 600000);
        CHECK_INT(pb(core)->chapter_ms[3], 6900000);
    }
    test_env_free(env);
}

static void test_next_and_prev_chapter_seek_to_chapter_starts(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 0);
    chapters(core);
    play_to(core, 700);
    tap(core, BS_ACTION_NEXT_CHAPTER);
    CHECK_STR(last_seek(env), "seek 1800 exact");
    CHECK(pb(core)->mini_bar);
    tap(core, BS_ACTION_NEXT_CHAPTER); /* quick presses add up too */
    CHECK_STR(last_seek(env), "seek 6900 exact");
    tap(core, BS_ACTION_NEXT_CHAPTER); /* in the last one: nothing */
    CHECK_INT(seeks(env), 2);
    play_to(core, 1850);
    advance(env, BS_SEEK_SETTLE_MS);
    tap(core, BS_ACTION_PREV_CHAPTER); /* well into a chapter: its start */
    CHECK_STR(last_seek(env), "seek 1800 exact");
    play_to(core, 1801);
    advance(env, 100);
    tap(core, BS_ACTION_PREV_CHAPTER); /* just past its start: the one before */
    CHECK_STR(last_seek(env), "seek 600 exact");
    test_env_free(env);
}

static void test_without_chapters_the_chapter_keys_do_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 700);
    tap(core, BS_ACTION_NEXT_CHAPTER);
    tap(core, BS_ACTION_PREV_CHAPTER);
    CHECK_INT(seeks(env), 0);
    CHECK_INT(pb(core)->chapter_count, 0);
    test_env_free(env);
}

/* ---- Burn-in ----------------------------------------------------------------- */

static int64_t resume_of(test_env *env, const char *key)
{
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL);
    free(path);
    int64_t out = -2;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT resume_ms FROM watch_state WHERE key = ?1", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_type(st, 0) == SQLITE_NULL ? -1 : sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

static void test_5_min_paused_dims_and_any_input_restores(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 1200);
    tap(core, BS_ACTION_SELECT); /* paused */
    advance(env, BS_BURN_IN_DIM_MS - 1);
    CHECK(!pb(core)->dimmed);
    CHECK(pb(core)->overlay);
    advance(env, 1);
    CHECK(pb(core)->dimmed);
    CHECK(!pb(core)->overlay);
    CHECK(!pb(core)->mini_bar);
    tap(core, BS_ACTION_SELECT); /* wakes it, and does nothing else */
    CHECK(!pb(core)->dimmed);
    CHECK(pb(core)->overlay);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    /* The timers start again from that input. */
    advance(env, BS_BURN_IN_DIM_MS - 1);
    CHECK(!pb(core)->dimmed);
    advance(env, 1);
    CHECK(pb(core)->dimmed);
    test_env_free(env);
}

static void test_30_min_paused_stops_with_the_resume_point_saved(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 1200);
    tap(core, BS_ACTION_SELECT);
    advance(env, BS_BURN_IN_STOP_MS - 1);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    advance(env, 1);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(fake_player_last(&env->player, ""), "stop");
    CHECK_INT(resume_of(env, "tmdb:1001"), 1200000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_OFF);
    test_env_free(env);
}

static void test_input_while_paused_puts_the_stop_off(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 1200);
    tap(core, BS_ACTION_SELECT);
    advance(env, 20 * MIN_MS);
    tap(core, BS_ACTION_UP); /* wakes it */
    advance(env, 20 * MIN_MS);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    advance(env, 10 * MIN_MS);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

static void test_burn_in_counts_only_while_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    advance(env, 40 * MIN_MS);
    CHECK(!pb(core)->dimmed);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    tap(core, BS_ACTION_SELECT);
    advance(env, BS_BURN_IN_DIM_MS);
    CHECK(pb(core)->dimmed);
    tap(core, BS_ACTION_PLAY_PAUSE); /* wakes */
    tap(core, BS_ACTION_PLAY_PAUSE); /* resumes */
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    advance(env, 40 * MIN_MS);
    CHECK(!pb(core)->dimmed);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    test_env_free(env);
}

/* ---- Presses and releases ----------------------------------------------------- */

static void test_other_screens_ignore_releases(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    up(core, BS_ACTION_RIGHT);
    CHECK_INT(model(core)->focus.item, 0); /* the grid didn't move */
    up(core, BS_ACTION_LEFT);
    CHECK(!model(core)->rail.focused);
    up(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    tap(core, BS_ACTION_SELECT); /* the page */
    up(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    up(core, BS_ACTION_MENU);
    CHECK(!model(core)->overlay.active);
    up(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

static void test_playback_ignores_repeats(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 400);
    send(core, BS_ACTION_RIGHT, BS_ACTION_REPEAT);
    send(core, BS_ACTION_SELECT, BS_ACTION_REPEAT);
    send(core, BS_ACTION_BACK, BS_ACTION_REPEAT);
    CHECK_INT(seeks(env), 0);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    test_env_free(env);
}

static void test_the_release_of_the_key_that_started_playback_does_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    tap(core, BS_ACTION_SELECT); /* the page */
    down(core, BS_ACTION_SELECT); /* Play */
    event(core, BS_PLAYER_DURATION, FILM_S);
    event(core, BS_PLAYER_LOADED, 1080);
    up(core, BS_ACTION_SELECT);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK(!pb(core)->overlay);
    test_env_free(env);
}

/* ---- The first key (Windows ticket 56) ------------------------------------------- */

static void raw_key(bs_core *core, const char *name, int code, bool down)
{
    bs_core_on_key(core, &(bs_raw_key){.name = name, .kernel_code = code, .down = down});
}

static void escape(bs_core *core)
{
    raw_key(core, "Escape", 1, true);
    raw_key(core, "Escape", 1, false);
}

static char key_log[8192];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    size_t n = strlen(key_log);
    snprintf(key_log + n, sizeof key_log - n, "%s\n", message);
}

/* Back (Escape) stops on its first press with the overlay hidden, also as
 * the very first key of the session, and during the start and the hold. */
static void test_the_first_escape_stops_playback(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    escape(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(fake_player_last(&env->player, ""), "stop");
    /* Starting: before the first frame. */
    tap(core, BS_ACTION_SELECT);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    escape(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

/* The stated exception (v1 issue 16): with the overlay shown, Back hides
 * it; the next Back stops. */
static void test_with_the_overlay_shown_the_first_escape_hides_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    tap(core, BS_ACTION_UP); /* the overlay, on the buttons */
    CHECK(pb(core)->overlay);
    escape(core);
    CHECK(!pb(core)->overlay);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    escape(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

/* winbox's case: the Escape that stopped the last film was still down
 * when the window lost the keyboard (the display going back), so SDL made
 * up its release with no key code and dropped the real one. The next
 * film's first Escape stops it. */
static void test_after_a_release_without_its_code_the_next_films_first_escape_stops_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    raw_key(core, "Escape", 1, true);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    raw_key(core, "Escape", 0, false); /* SDL_ResetKeyboard's */
    tap(core, BS_ACTION_SELECT);       /* Play again */
    event(core, BS_PLAYER_LOADED, 1080);
    play_to(core, 100);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    escape(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(fake_player_count(&env->player, "stop"), 2);
    test_env_free(env);
}

/* And when no release came at all: a press of a key still held is a new
 * press, so the first Escape stops. */
static void test_after_a_lost_release_the_next_films_first_escape_stops_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_at(env, 100);
    raw_key(core, "Escape", 1, true); /* its release never comes */
    tap(core, BS_ACTION_SELECT);
    event(core, BS_PLAYER_LOADED, 1080);
    play_to(core, 100);
    raw_key(core, "Escape", 1, true);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

/* The first bound key of each session is logged at debug: the state, the
 * key, the Action and what took it; later keys aren't. Ticket 66: a
 * modifier alone (winbox's run-sheet Alt tap, or Shift, the fast
 * modifier), an unbound key or an OS repeat doesn't take the line. */
static void test_the_first_bound_key_of_each_playback_is_logged_with_what_took_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    key_log[0] = 0;
    bs_log_set_level(BS_LOG_DEBUG);
    bs_log_set_sink(capture, NULL);
    playing_at(env, 100);
    fake_clock_advance(&env->clock, 1000);
    raw_key(core, "Left Alt", 56, true); /* the run sheet's Alt tap */
    raw_key(core, "Left Alt", 56, false);
    raw_key(core, "Left Shift", 42, true); /* bound, but a modifier alone */
    raw_key(core, "Left Shift", 42, false);
    raw_key(core, "F7", 65, true); /* not bound */
    raw_key(core, "F7", 65, false);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    fake_clock_advance(&env->clock, 1500);
    raw_key(core, "Up", 103, true); /* the overlay */
    raw_key(core, "Up", 103, false);
    escape(core);                   /* hides it: not logged */
    escape(core);                   /* stops */
    tap(core, BS_ACTION_SELECT);    /* again */
    event(core, BS_PLAYER_LOADED, 1080);
    play_to(core, 100);
    bs_core_on_key(core, &(bs_raw_key){.name = "Escape", .kernel_code = 1, .down = true, .repeat = true});
    escape(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    bs_log_set_sink(NULL, NULL);
    bs_log_set_level(BS_LOG_INFO);
    CHECK_CONTAINS(key_log, "first key of this playback (playing, overlay hidden, 2500 ms after Play): \"Up\" (code "
                            "103) -> up, pressed; taken by playback: acted\n");
    CHECK_NOT_CONTAINS(key_log, "\"Left Alt\"");
    CHECK_NOT_CONTAINS(key_log, "\"Left Shift\"");
    CHECK_NOT_CONTAINS(key_log, "\"F7\"");
    CHECK_NOT_CONTAINS(key_log, "first key of this playback (playing, overlay shown");
    CHECK_NOT_CONTAINS(key_log, "OS repeat");
    CHECK_CONTAINS(key_log, "first key of this playback (playing, overlay hidden, 0 ms after Play): \"Escape\" (code 1) "
                            "-> back, pressed; taken by playback: stopped\n");
    /* Ticket 66: logged as the key is taken, before the stop (whose
     * display restore is synchronous on Windows), not after it. */
    const char *esc = strstr(key_log, "\"Escape\" (code 1) -> back, pressed; taken by playback: stopped\n");
    CHECK(esc && strstr(esc, "stopped by the user: "));
    /* One line per session. */
    const char *first = strstr(key_log, "first key of this playback");
    const char *second = first ? strstr(first + 1, "first key of this playback") : NULL;
    CHECK(second && !strstr(second + 1, "first key of this playback"));
    test_env_free(env);
}

/* Ticket 66: a stop while starting is logged before the stop too, saying
 * what took it. */
static void test_the_first_key_is_logged_before_a_stop_while_starting(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    tap(core, BS_ACTION_SELECT); /* the page */
    tap(core, BS_ACTION_SELECT); /* Play */
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    key_log[0] = 0;
    bs_log_set_level(BS_LOG_DEBUG);
    bs_log_set_sink(capture, NULL);
    escape(core);
    bs_log_set_sink(NULL, NULL);
    bs_log_set_level(BS_LOG_INFO);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    const char *line = strstr(key_log, "-> back, pressed; taken by playback: stopped (starting)\n");
    CHECK(line != NULL);
    CHECK(line && strstr(line, "stopped by the user: "));
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests start on Movies */
    RUN(test_the_overlay_starts_hidden);
    RUN(test_toggle_fullscreen_works_during_playback);
    RUN(test_the_keys_overlay_over_a_film_takes_the_keys);
    RUN(test_ok_pauses_and_shows_the_overlay_on_the_bar);
    RUN(test_ok_while_paused_resumes_and_hides_it);
    RUN(test_the_overlay_stays_while_paused);
    RUN(test_up_and_down_show_it_on_the_buttons_and_it_hides_after_4_s);
    RUN(test_on_the_buttons_left_and_right_move_focus_without_wrapping);
    RUN(test_back_hides_the_overlay_and_back_again_stops);
    RUN(test_ends_at_is_now_plus_the_time_left_and_moves_on_while_paused);
    RUN(test_left_and_right_seek_10_s_exactly_with_the_mini_bar);
    RUN(test_quick_taps_add_up);
    RUN(test_seeks_stop_at_the_ends);
    RUN(test_seeking_works_while_paused_and_keeps_it_paused);
    RUN(test_nothing_seeks_while_starting);
    RUN(test_holding_right_scrubs_a_preview_that_accelerates_to_1_percent);
    RUN(test_holding_left_scrubs_back_and_stops_at_the_start);
    RUN(test_back_cancels_a_scrub_without_stopping);
    RUN(test_a_scrub_on_the_overlay_bar_keeps_the_overlay_up);
    RUN(test_another_key_during_a_tap_seeks_the_tap_first);
    RUN(test_shift_tap_seeks_60_s_and_letting_go_of_shift_goes_back_to_10);
    RUN(test_shift_hold_scrubs_5_percent_a_step);
    RUN(test_lb_rb_and_ff_rw_take_60_s_taps_and_fast_scrubs);
    RUN(test_chapters_are_on_the_bar);
    RUN(test_next_and_prev_chapter_seek_to_chapter_starts);
    RUN(test_without_chapters_the_chapter_keys_do_nothing);
    RUN(test_5_min_paused_dims_and_any_input_restores);
    RUN(test_30_min_paused_stops_with_the_resume_point_saved);
    RUN(test_input_while_paused_puts_the_stop_off);
    RUN(test_burn_in_counts_only_while_paused);
    RUN(test_other_screens_ignore_releases);
    RUN(test_playback_ignores_repeats);
    RUN(test_the_release_of_the_key_that_started_playback_does_nothing);
    RUN(test_the_first_escape_stops_playback);
    RUN(test_with_the_overlay_shown_the_first_escape_hides_it);
    RUN(test_after_a_release_without_its_code_the_next_films_first_escape_stops_it);
    RUN(test_after_a_lost_release_the_next_films_first_escape_stops_it);
    RUN(test_the_first_bound_key_of_each_playback_is_logged_with_what_took_it);
    RUN(test_the_first_key_is_logged_before_a_stop_while_starting);
    return test_report();
}
