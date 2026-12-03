/* Display mode switching and the hold (ticket 10): a film whose frame rate
 * the display doesn't match switches it, holds paused on the hold screen
 * for the config's delay by direction (timed from applied()), sets
 * display-fps-override to the new rate and only then starts audio and video;
 * a match, switching turned off, a backend that can't switch or a failed()
 * plays at the current rate; the end of playback (and Back during the hold)
 * puts the original mode back. Actions, scripted Player events, fake
 * display answers and Clock advances in; the Player's and the display's
 * recorded commands and the Screen Model out. The pure rate rules
 * (core/display_rules.h) are checked as a table at the end. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/display_rules.h"
#include "core/store/state.h"
#include "harness.h"

#define FILM 24000.0 / 1001.0

/* ---- Driving it ------------------------------------------------------------ */

/* The minimal config, a rule mapping Radarr's /movies to the stand-in
 * share, and `playback` lines in [playback]. */
static bs_core *start_fps(test_env *env, const char *playback, double alien_fps);
static bs_core *start(test_env *env, const char *playback) { return start_fps(env, playback, 0); }

/* Alien's mediaInfo.videoDynamicRangeType for the next start (HDR output's
 * ticket 03; with a frame rate only). */
static const char *alien_range;

/* As start, with Radarr's mediaInfo.videoFps for Alien (0 = none). */
static bs_core *start_fps(test_env *env, const char *playback, double alien_fps)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n[playback]\n%s\n", test_minimal_config,
                              env->share_dir, playback ? playback : "");
    const bs_config_result *r = test_env_load_config(env, toml);
    CHECK(r->config != NULL);
    free(toml);
    fake_movie movies[] = {
        {.tmdb = 1001, .title = "Alien", .year = 1979, .file = "/movies/alien.mkv",
         .date_added = "2026-01-01T00:00:00Z", .fanart = "9", .clearlogo = "5", .fps = alien_fps,
         .dynamic_range = alien_range},
        {.tmdb = 1002, .title = "Brazil", .year = 1985, .file = "/movies/brazil.mkv",
         .date_added = "2026-01-01T00:00:00Z"},
    };
    test_env_write(env, "share/alien.mkv", "not really a video", 0644);
    test_env_write(env, "share/brazil.mkv", "not really a video", 0644);
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = test_env_start(env);
    bs_core_tick(core); /* the startup sync */
    return core;
}

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }
static bs_playback_phase phase(bs_core *core) { return model(core)->playback.phase; }

static void advance(test_env *env, int64_t ms)
{
    fake_clock_advance(&env->clock, ms);
    int64_t due = bs_core_next_deadline_ms(env->core);
    if (due >= 0 && env->clock.monotonic_ms >= due)
        bs_core_tick(env->core);
}

/* From the grid: the `index`th Movie's page, then Play. */
static void play(bs_core *core, int index)
{
    for (int i = 0; i < index; i++)
        press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT); /* the page */
    press(core, BS_ACTION_SELECT); /* Play */
}

/* mpv's first frame, with the file's frame rate (0 = unknown). */
static void loaded(bs_core *core, double fps)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = 7000});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 2160, .fps = fps});
}

static void answer(test_env *env, bool applied) { fake_display_answer(&env->display, env->core, applied); }

static size_t unpaused(test_env *env) { return fake_player_count(&env->player, "pause no"); }

/* Plays the film past its hold: switch, applied(), the 5.5 s. */
static void play_film_past_the_hold(test_env *env)
{
    play(env->core, 0);
    loaded(env->core, FILM);
    answer(env, true);
    advance(env, 5500);
}

/* ---- Switching and the hold -------------------------------------------------- */

static void test_a_film_switches_holds_5_5_s_from_applied_then_starts_at_the_new_rate(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, 23.976023);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK(model(core)->playback.video);
    /* Waiting for applied(): only the 10 s safety limit runs. */
    advance(env, 9000);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(unpaused(env), 0);
    answer(env, true);
    advance(env, 5499);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(unpaused(env), 0); /* audio is held with the picture */
    CHECK_INT(fake_player_count(&env->player, "display-fps-override"), 0);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(unpaused(env), 1);
    /* The new rate goes to mpv before audio and video start together. */
    size_t n = env->player.commands.count;
    CHECK(n >= 2);
    CHECK_STR(env->player.commands.items[n - 2], "display-fps-override 23.976");
    CHECK_STR(env->player.commands.items[n - 1], "pause no");
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    test_env_free(env);
}

/* A compositor that never answers doesn't hold the Household forever. */
static void test_no_answer_in_10_s_plays_at_the_current_rate(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 9999);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(unpaused(env), 1);
    /* PB-12: the request is forgotten, so the next Play doesn't wait for
     * it; an answer after that is dropped by the adapter. */
    CHECK_STR(fake_display_last(&env->display), "forget");
    answer(env, true);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(env->player.commands.items[env->player.commands.count - 1], "pause no");
    test_env_free(env);
}

/* PB-12: an answer that never comes is forgotten at the 10 s timeout. The
 * switch counts as made, so Stop puts the display back at once, and the
 * next Play switches without waiting for the lost answer. */
static void test_a_lost_answer_is_forgotten_and_the_next_play_does_not_wait_for_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    advance(env, 10000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_display_last(&env->display), "forget");
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);
    advance(env, 5000); /* past the re-lock */
    press(core, BS_ACTION_SELECT); /* Play again */
    loaded(core, FILM);
    CHECK_INT(fake_display_count(&env->display, "switch"), 2);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    test_env_free(env);
}

/* ports.h: an adapter may leave every member it lists as optional NULL.
 * The core then plays, switches, survives the Display going and coming
 * back, stops and plays again, with no call through a NULL member. */
static void test_every_optional_port_member_may_be_null(void)
{
    test_env *env = test_env_new();
    env->fs.port.probe_start = NULL;
    env->player.port.set_audio_track = NULL;
    env->player.port.set_subtitle_track = NULL;
    env->player.port.set_display_fps_override = NULL;
    env->player.port.release_audio = NULL;
    env->player.port.audio_release_ms = 6000; /* would ask release_audio, which is NULL */
    env->display.port.restore_mode = NULL;
    env->display.port.forget = NULL;
    env->display.port.backstop = NULL;
    env->artwork.port.forget = NULL;
    env->artwork.port.set_paused = NULL;
    env->artwork.port.keep_only = NULL;
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    advance(env, 6000); /* the release timer, in place of release_audio */
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    advance(env, 10000); /* no answer: forgotten, with no forget to call */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    fake_display_gone(&env->display, core);
    advance(env, 1000);
    fake_display_back(&env->display, core, NULL);
    advance(env, 10000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* the re-switch hold ended paused, the overlay up (ticket 260) */
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    advance(env, 10000);
    CHECK(top_kind(core) != BS_SCREEN_playback);
    CHECK_INT(fake_player_count(&env->player, "display-fps-override"), 0);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    press(core, BS_ACTION_SELECT); /* Play again */
    loaded(core, 0);
    CHECK(top_kind(core) == BS_SCREEN_playback);
    test_env_free(env);
}

/* PB-12: Back in the hold, Play again: the next film waits on the first
 * switch's answer. That switch fails, so nothing is put back, and the next
 * film decides at once instead of holding until the 10 s timeout. */
static void test_a_failed_switch_of_a_stopped_session_lets_the_next_play_decide_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    press(core, BS_ACTION_BACK); /* stops in the hold: put back once answered */
    press(core, BS_ACTION_SELECT); /* Play again */
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    answer(env, false);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    CHECK_INT(fake_display_count(&env->display, "switch"), 2); /* its own switch, now */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    test_env_free(env);
}

/* After the hold, the Playback Overlay's input works as usual (10 + 12):
 * a tap of Right seeks 10 s. During the hold it does nothing. */
static void test_seeking_works_after_the_hold_and_not_during_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT});
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT, .phase = BS_ACTION_RELEASE});
    CHECK_INT(fake_player_count(&env->player, "seek"), 0);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = 100});
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT});
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT, .phase = BS_ACTION_RELEASE});
    CHECK_INT(fake_player_count(&env->player, "seek 110 exact"), 1);
    test_env_free(env);
}

static void test_back_to_60_holds_4_5_s(void)
{
    test_env *env = test_env_new();
    env->display.current.refresh_hz = 24.0; /* the desktop runs at 24 */
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, 60000.0 / 1001.0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@59.94");
    answer(env, true);
    advance(env, 4499);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 59.9401");
    test_env_free(env);
}

static void test_between_59_94_and_60_holds_4_s(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, 59.94);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@59.94");
    answer(env, true);
    advance(env, 3999);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_the_delays_come_from_the_config(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "relock_delay_film = \"2s\"\nrelock_delay_60 = \"1s\"");
    play(core, 0);
    loaded(core, 25.0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@25");
    answer(env, true);
    advance(env, 1999);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_the_hold_screen_carries_the_fanart_and_clearlogo(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    /* While loading, too: the hold screen shows from the start. */
    CHECK_STR(model(core)->info.images[BS_IMAGE_FANART], "radarr:1:fanart:9");
    loaded(core, FILM);
    const bs_screen_model *m = model(core);
    CHECK_INT(m->playback.phase, BS_PLAYBACK_HOLD);
    CHECK(m->info.present);
    CHECK_STR(m->info.images[BS_IMAGE_FANART], "radarr:1:fanart:9");
    CHECK_STR(m->info.images[BS_IMAGE_CLEARLOGO], "radarr:1:clearlogo:5");
    CHECK(m->playback.message == NULL); /* no text */
    test_env_free(env);
}

static void test_ok_during_the_hold_does_not_start_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    answer(env, true);
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_PLAY_PAUSE);
    press(core, BS_ACTION_MENU);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(fake_player_count(&env->player, "pause"), 0);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

/* ---- No switch ------------------------------------------------------------------ */

static void test_a_rate_that_already_matches_starts_at_once_at_the_current_rate(void)
{
    test_env *env = test_env_new();
    env->display.current.refresh_hz = 23.976;
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, 23.976023);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    test_env_free(env);
}

static void test_30_and_60_fps_on_a_60_hz_display_do_not_switch(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, 30.0);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(fake_display_count(&env->display, ""), 0); /* nothing to put back */
    press(core, BS_ACTION_BACK);
    play(core, 1);
    loaded(core, 60.0);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_switching_turned_off_plays_at_the_current_rate(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "refresh_rate_switching = false");
    play(core, 0);
    loaded(core, FILM);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    test_env_free(env);
}

static void test_a_backend_that_cannot_switch_plays_at_once_and_leaves_the_rate_to_mpv(void)
{
    test_env *env = test_env_new();
    env->display.can_switch = false; /* gamescope, X11 */
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_player_count(&env->player, "display-fps-override"), 0);
    test_env_free(env);
}

static void test_an_unknown_frame_rate_plays_at_the_current_rate(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, 0);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    test_env_free(env);
}

static void test_a_switch_that_cannot_be_asked_for_plays_at_the_current_rate(void)
{
    test_env *env = test_env_new();
    env->display.refuse = true; /* no such mode, or the marker couldn't be written */
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    test_env_free(env);

    /* PB-8: 25 fps on a display with neither 25 nor 50 Hz: both are asked
     * for, once each, and it plays at 60. */
    env = test_env_new();
    env->display.no_mode_hz[0] = 25;
    env->display.no_mode_hz[1] = 50;
    env->display.no_mode_count = 2;
    core = start(env, NULL);
    play(core, 0);
    loaded(core, 25);
    CHECK_INT(fake_display_count(&env->display, "refused switch 3840x2160@25"), 1);
    CHECK_INT(fake_display_count(&env->display, "refused switch 3840x2160@50"), 1);
    CHECK_INT(fake_display_count(&env->display, "switch"), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    test_env_free(env);
}

/* PB-8: a display without the content's own rate gets the next rate that
 * plays it evenly: 50 Hz for 25 fps, 59.94 Hz for 29.97 fps. */
static void check_next_rate(double fps, double missing, const char *want, const char *override)
{
    test_env *env = test_env_new();
    env->display.no_mode_hz[0] = missing;
    env->display.no_mode_count = 1;
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, fps);
    CHECK_INT(fake_display_count(&env->display, "refused switch"), 1);
    CHECK_STR(fake_display_last(&env->display), want);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), override);
    test_env_free(env);
}

static void test_a_rate_the_display_lacks_tries_the_next_that_plays_evenly(void)
{
    check_next_rate(25, 25, "switch 3840x2160@50", "display-fps-override 50");
    check_next_rate(30000.0 / 1001.0, 30000.0 / 1001.0, "switch 3840x2160@59.94", "display-fps-override 59.9401");
}

/* PB-8: the early switch, from the catalog's rate, does the same. */
static void test_an_early_switch_also_tries_the_next_rate(void)
{
    test_env *env = test_env_new();
    env->display.no_mode_hz[0] = 25;
    env->display.no_mode_count = 1;
    bs_core *core = start_fps(env, NULL, 25);
    play(core, 0);
    CHECK_INT(phase(core), BS_PLAYBACK_STARTING);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@50");
    test_env_free(env);
}

static void test_failed_plays_at_once_at_the_current_rate_and_nothing_is_put_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    answer(env, false);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(unpaused(env), 1);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    test_env_free(env);
}

/* ---- Putting the display back ---------------------------------------------------- */

static void test_stopping_puts_the_original_mode_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);
    CHECK(env->display.current.refresh_hz == 60.0);
    CHECK_INT(fake_display_count(&env->display, ""), 2);
    test_env_free(env);
}

static void test_the_end_of_the_file_and_closing_also_put_it_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = BS_PLAYER_END_EOF});
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);

    press(core, BS_ACTION_BACK);
    play_film_past_the_hold(env);
    CHECK_INT(fake_display_count(&env->display, "switch"), 2);
    test_env_stop(env); /* bigscreen closing mid-film */
    CHECK_INT(fake_display_count(&env->display, "restore"), 2);
    test_env_free(env);
}

static void test_back_during_the_hold_stops_and_puts_the_display_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 2000);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(fake_player_last(&env->player, ""), "stop");
    CHECK_INT(unpaused(env), 0);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    /* The hold's end, had it come, changes nothing now. */
    advance(env, 5000);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(unpaused(env), 0);
    test_env_free(env);
}

static void test_back_before_applied_puts_it_back_once_the_switch_is_answered(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    press(core, BS_ACTION_STOP);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0); /* one request at a time */
    answer(env, true);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);
    CHECK(env->display.current.refresh_hz == 60.0);
    test_env_free(env);
}

static void test_back_before_a_failed_switch_has_nothing_to_put_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    press(core, BS_ACTION_BACK);
    answer(env, false);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    test_env_free(env);
}

static void test_playing_again_while_the_restore_is_answered_waits_for_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    press(core, BS_ACTION_BACK); /* restore asked, not answered yet */
    ANSWER_STOP(core);
    press(core, BS_ACTION_SELECT); /* Play again at once */
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    answer(env, true); /* back at 60: switch again */
    CHECK_INT(fake_display_count(&env->display, "switch"), 2);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_a_60_hz_film_right_after_a_restore_waits_for_the_re_lock(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    answer(env, true); /* put back to 60: the TV re-locks for 4.5 s */
    press(core, BS_ACTION_BACK);
    advance(env, 1000);
    play(core, 1);
    loaded(core, 60.0);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1); /* no switch needed */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 3499);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    test_env_free(env);
}

/* ---- The audio device across mode changes (ticket 52) ------------------------ */

/* BIGSCREEN_EXP_AUDIO_AFTER_HOLD: the Player says the audio device stays
 * open 6 s after audio stops (PipeWire's idle sink), and no mode change is
 * asked before that. */
static test_env *quiet_env(void)
{
    test_env *env = test_env_new();
    env->player.port.audio_release_ms = 6000;
    return env;
}

static void test_with_the_audio_wait_stopping_puts_it_back_once_the_audio_device_has_closed(void)
{
    test_env *env = quiet_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 60000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(fake_player_last(&env->player, ""), "stop"); /* the file is stopped first */
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms + 6000);
    advance(env, 5999);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 1);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);
    CHECK(env->display.current.refresh_hz == 60.0);
    test_env_free(env);
}

static void test_with_the_audio_wait_a_long_pause_before_stopping_puts_it_back_at_once(void)
{
    test_env *env = quiet_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    advance(env, 6000);
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

static void test_with_the_audio_wait_back_during_the_hold_puts_it_back_at_once(void)
{
    test_env *env = quiet_env();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 2000);
    press(core, BS_ACTION_BACK); /* no audio played: mpv loaded paused keeps the device closed */
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

static void test_with_the_audio_wait_playing_again_at_the_same_rate_keeps_the_mode(void)
{
    test_env *env = quiet_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    advance(env, 1000);
    press(core, BS_ACTION_SELECT); /* Play again */
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING); /* already at 23.976: no switch, no hold */
    advance(env, 10000);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0); /* the put-off restore is dropped */
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    advance(env, 6000);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

static void test_with_the_audio_wait_a_switch_right_after_a_film_holds_until_the_device_has_closed(void)
{
    test_env *env = quiet_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    press(core, BS_ACTION_BACK);
    advance(env, 2000);
    play(core, 1);
    loaded(core, 60.0); /* the display is still at 23.976: back to 60 */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    advance(env, 3999);
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    advance(env, 1);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@60");
    answer(env, true);
    advance(env, 4500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_with_the_audio_wait_closing_puts_it_back_at_once(void)
{
    test_env *env = quiet_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold(env);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    test_env_stop(env); /* bigscreen closing during the wait */
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    test_env_free(env);
}

/* ---- Closing the audio device before a mode change (ticket 52c) -------------- */

/* As quiet_env, with the Player's release_audio: before each mode change
 * the core asks the Player to close the audio device and goes ahead on its
 * answer; the 6 s stays as the cap and the fallback. */
static test_env *release_env(void)
{
    test_env *env = quiet_env();
    env->player.port.release_audio = fake_player_release_audio;
    return env;
}

static void released(bs_core *core, bool closed)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_AUDIO_RELEASED, .number = closed ? 1 : 0});
}

static size_t releases(test_env *env) { return fake_player_count(&env->player, "release audio"); }

/* The first frame's switch, after the Player's answer, then past the hold. */
static void play_film_past_the_hold_with_release(test_env *env)
{
    play(env->core, 0);
    loaded(env->core, FILM);
    released(env->core, true);
    answer(env, true);
    advance(env, 5500);
}

static void test_with_release_every_switch_waits_for_the_player_to_close_the_audio_device(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    CHECK_INT(releases(env), 1);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    advance(env, 20);
    released(core, true);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(releases(env), 1);
    test_env_free(env);
}

static void test_with_release_stopping_puts_it_back_as_soon_as_the_audio_device_has_closed(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold_with_release(env);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 60000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    /* The file is stopped, then the Player asked to close the device. */
    size_t n = env->player.commands.count;
    CHECK_STR(env->player.commands.items[n - 2], "stop");
    CHECK_STR(env->player.commands.items[n - 1], "release audio");
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 30);
    released(core, true);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);
    CHECK(env->display.current.refresh_hz == 60.0);
    advance(env, 10000);
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    test_env_free(env);
}

/* Not pipewire-pulse, no sound server: the timer, as without release_audio. */
static void test_with_release_a_player_that_cannot_close_it_falls_back_to_the_timer(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, FILM);
    released(core, false); /* nothing played yet: the timer has run out */
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    advance(env, 5500);
    advance(env, 60000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(releases(env), 2);
    advance(env, 30);
    released(core, false);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 5969);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 1);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* No answer at all: the change goes ahead after audio_release_ms, and a
 * late answer changes nothing. */
static void test_with_release_no_answer_goes_ahead_after_the_cap(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold_with_release(env);
    advance(env, 60000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(releases(env), 2);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms + 6000);
    advance(env, 5999);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 1);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    released(core, true); /* late */
    answer(env, true);
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    CHECK_INT(releases(env), 2);
    test_env_free(env);
}

/* Play right after Stop: the early switch from the catalog's rate waits
 * for the answer, then goes ahead before the first frame. */
static void test_with_release_the_early_switch_waits_for_the_answer(void)
{
    test_env *env = release_env();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    CHECK_INT(releases(env), 1);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(fake_player_count(&env->player, "load "), 1); /* the file loads meanwhile */
    CHECK_INT(phase(core), BS_PLAYBACK_STARTING);
    advance(env, 10);
    released(core, true);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK_INT(phase(core), BS_PLAYBACK_STARTING);
    answer(env, true);
    advance(env, 700);
    loaded(core, 23.976023);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 4800);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    test_env_free(env);
}

/* The first frame comes before the answer: it decides, holding for it. */
static void test_with_release_a_first_frame_before_the_answer_holds_for_it(void)
{
    test_env *env = release_env();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    loaded(core, 23.976023);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    released(core, true);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

/* Auto-play's case, a film at another rate right after one: the switch
 * waits for the answer, not the 6 s. */
static void test_with_release_a_switch_right_after_a_film_waits_for_the_answer(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold_with_release(env);
    press(core, BS_ACTION_BACK); /* release asked; not answered yet */
    ANSWER_STOP(core);
    press(core, BS_ACTION_BACK);
    play(core, 1);
    loaded(core, 60.0); /* the display is still at 23.976: back to 60 */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    CHECK_INT(releases(env), 2); /* the one asked at Back serves */
    advance(env, 25);
    released(core, true);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@60");
    answer(env, true);
    advance(env, 4500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

/* Audio plays again before the answer: it no longer counts, and the next
 * change asks again. */
static void test_with_release_an_answer_after_audio_played_again_is_ignored(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold_with_release(env);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    press(core, BS_ACTION_SELECT); /* Play again at once */
    loaded(core, FILM); /* already at 23.976: plays */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    released(core, true);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 10000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(releases(env), 3);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    released(core, true);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* Audio plays again while a release is out, which then never answers:
 * the cap from that old ask isn't enough, as audio played since. The
 * timer's rule from the last audio holds too. */
static void test_with_release_a_stale_ask_with_no_answer_also_waits_for_the_timer(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold_with_release(env);
    press(core, BS_ACTION_BACK); /* asked; never answered */
    ANSWER_STOP(core);
    CHECK_INT(releases(env), 2);
    press(core, BS_ACTION_SELECT); /* Play again at once */
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 3000);
    press(core, BS_ACTION_BACK); /* audio stopped 3 s after the ask */
    ANSWER_STOP(core);
    advance(env, 3000);           /* the old ask's cap */
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 2999);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 1); /* 6 s after audio last played */
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* bigscreen closing while a release is out: the display goes back at once,
 * without waiting for the answer. */
static void test_with_release_closing_mid_release_puts_it_back_at_once(void)
{
    test_env *env = release_env();
    bs_core *core = start(env, NULL);
    play_film_past_the_hold_with_release(env);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(releases(env), 2);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    test_env_stop(env);
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    test_env_free(env);
}

/* Back while the early switch waits: the answer switches nothing, and the
 * next Play asks again rather than trusting it. */
static void test_with_release_back_while_the_early_switch_waits_switches_nothing(void)
{
    test_env *env = release_env();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    CHECK_INT(releases(env), 1);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    released(core, true);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    advance(env, 60000);
    press(core, BS_ACTION_SELECT); /* Play again */
    CHECK_INT(releases(env), 2);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    released(core, true);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    test_env_free(env);
}

/* ---- Switching early, from the catalog's frame rate ------------------------- */

/* Radarr's mediaInfo says 23.976: the switch is asked before the file
 * loads, the session stays starting (mpv paused, the hold screen up), and
 * the first frame holds only for what is left of the Settle hold. */
/* ---- The Display's HDR (HDR output's ticket 03) ------------------------------ */

/* A start with hdr_switching on, Alien's catalog saying `range` at 23.976
 * fps, and a Display that can turn HDR on (`hdr` now). */
static bs_core *start_hdr(test_env *env, const char *extra, const char *range, bs_display_hdr hdr)
{
    char *playback = bs_xasprintf("hdr_switching = true\n%s", extra ? extra : "");
    alien_range = range;
    bs_core *core = start_fps(env, playback, 23.976);
    alien_range = NULL;
    free(playback);
    env->display.current.hdr = hdr;
    env->display.current.hdr_capable = true;
    return core;
}

/* mpv's first frame, with the Player's word on HDR. */
static void loaded_hdr(bs_core *core, double fps, bool offer)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = 7000});
    bs_core_on_player_event(core,
                            &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 2160, .fps = fps, .hdr_offer = offer});
}

/* An HDR film on an SDR desktop: HDR goes on with the early rate switch,
 * in one request (one re-lock), and back off with the restore. */
static void test_an_hdr_film_turns_hdr_on_with_the_rate_and_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_hdr(env, NULL, "HDR10", BS_DISPLAY_HDR_OFF);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976 hdr on");
    answer(env, true);
    CHECK_INT(env->display.current.hdr, BS_DISPLAY_HDR_ON);
    loaded_hdr(core, 23.976023, true);
    advance(env, 8000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60 hdr off");
    test_env_free(env);
}

/* HDR the Household has on stays on, for HDR and SDR alike; with
 * hdr_switching off (the default) nothing asks for HDR. */
static void test_hdr_already_on_or_switching_off_asks_no_hdr(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_hdr(env, NULL, "HDR10", BS_DISPLAY_HDR_ON);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    loaded_hdr(core, 23.976023, true);
    advance(env, 5500);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);

    env = test_env_new();
    alien_range = "HDR10";
    core = start_fps(env, NULL, 23.976);
    alien_range = NULL;
    env->display.current.hdr = BS_DISPLAY_HDR_OFF;
    env->display.current.hdr_capable = true;
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    test_env_free(env);
}

/* HDR the Household turns on by hand during an SDR film stays on at the
 * restore: only HDR bigscreen turned on goes back. */
static void test_hdr_turned_on_by_hand_stays_on_at_the_restore(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_hdr(env, NULL, "", BS_DISPLAY_HDR_OFF);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    loaded_hdr(core, 23.976023, false);
    advance(env, 5500);
    env->display.current.hdr = BS_DISPLAY_HDR_ON; /* Plasma's switch, by hand */
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* With rate switching off, or the rate already right, HDR goes on alone. */
static void test_hdr_switches_alone_when_the_rate_stays(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_hdr(env, "refresh_rate_switching = false\n", "DV HDR10", BS_DISPLAY_HDR_OFF);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@60 hdr on");
    answer(env, true);
    loaded_hdr(core, 23.976023, true);
    /* The TV changes picture modes and the AVR re-locks its audio:
     * relock_delay_hdr (8 s), not the 4 s a 60 Hz mode change gets. */
    advance(env, 7999);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60 hdr off");
    test_env_free(env);
}

/* An SDR film, or a title whose HDR item is off, asks no HDR. */
static void test_sdr_films_and_titles_with_hdr_off_ask_no_hdr(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_hdr(env, NULL, "", BS_DISPLAY_HDR_OFF);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    loaded_hdr(core, 23.976023, false);
    advance(env, 5500);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    test_env_free(env);

    env = test_env_new();
    core = start_hdr(env, NULL, "HDR10", BS_DISPLAY_HDR_OFF);
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    CHECK(sqlite3_open(path, &db) == SQLITE_OK);
    char *error = NULL;
    CHECK(bs_state_remember_hdr(db, "tmdb:1001", true, &error));
    free(error);
    sqlite3_close(db);
    free(path);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    loaded_hdr(core, 23.976023, true);
    advance(env, 5500);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    test_env_free(env);
}

/* Dolby Vision alone (no HDR10 base layer) is unknown to the catalog: the
 * rate goes early, HDR at the first frame if the Player can send it. */
static void test_an_unknown_range_turns_hdr_on_at_the_first_frame(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_hdr(env, NULL, "DV", BS_DISPLAY_HDR_OFF);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    loaded_hdr(core, 23.976023, true);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976 hdr on");
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    answer(env, true);
    advance(env, 8000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60 hdr off");
    test_env_free(env);
}

/* The catalog says HDR but this window can't send it (8-bit): HDR goes
 * back off at the first frame, and the next play doesn't turn it on early. */
static void test_a_window_that_cant_send_hdr_turns_it_back_off_and_not_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_hdr(env, NULL, "HDR10", BS_DISPLAY_HDR_OFF);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976 hdr on");
    answer(env, true);
    loaded_hdr(core, 23.976023, false);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976 hdr off");
    answer(env, true);
    advance(env, 8000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);
    advance(env, 10000);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    test_env_free(env);
}

static void test_a_catalog_frame_rate_switches_before_the_first_frame(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK_INT(phase(core), BS_PLAYBACK_STARTING);
    CHECK(env->display.marker); /* written before the switch */
    /* The switch is asked before the file loads. */
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    CHECK_INT(unpaused(env), 0);
    advance(env, 1000);
    answer(env, true); /* applied after 1 s: Settle runs from here, to 6.5 s */
    CHECK_INT(phase(core), BS_PLAYBACK_STARTING);
    CHECK_INT(unpaused(env), 0);
    advance(env, 690);
    loaded(core, 23.976023); /* mpv agrees */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    advance(env, 4809);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(unpaused(env), 0); /* audio is held with the picture */
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    size_t n = env->player.commands.count;
    CHECK_STR(env->player.commands.items[n - 2], "display-fps-override 23.976");
    CHECK_STR(env->player.commands.items[n - 1], "pause no");
    /* Back puts the original mode back, as ever. */
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* The first frame comes before the switch is answered: it holds for the
 * answer, then for Settle from applied(). */
static void test_the_first_frame_before_the_early_answer_holds_for_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    advance(env, 690);
    loaded(core, 23.976023);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 310);
    answer(env, true);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 5499);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    test_env_free(env);
}

/* The Settle hold is already over by the first frame (a slow open): it
 * starts at once. */
static void test_a_first_frame_after_settle_starts_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    answer(env, true);
    advance(env, 6000);
    loaded(core, 23.976023);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    test_env_free(env);
}

/* mpv says 25 where the catalog said 23.976: switched again, and the
 * Settle hold runs from the second applied(). */
static void test_mpv_disagreeing_switches_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    answer(env, true);
    advance(env, 700);
    loaded(core, 25.0);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(fake_display_count(&env->display, "switch"), 2);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@25");
    advance(env, 9000);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD); /* waiting for applied() */
    answer(env, true);
    advance(env, 5499);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 25");
    /* The original mode is still the one put back. */
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* mpv disagrees while the early switch is still in flight: checked once
 * it is answered. */
static void test_mpv_disagreeing_before_the_answer_switches_again_after_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    loaded(core, 24.0);
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    answer(env, true);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@24");
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 24");
    test_env_free(env);
}

/* mpv says 60 fps: the 60 Hz the display had was right, so it is put back
 * and the start holds for that re-lock (4.5 s back to 60). */
static void test_mpv_wanting_the_original_rate_puts_it_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    answer(env, true);
    loaded(core, 60.0);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    answer(env, true);
    CHECK(!env->display.marker);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 4499);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    CHECK_INT(fake_display_count(&env->display, "switch"), 1);
    test_env_free(env);
}

/* mpv can't tell the rate: the catalog's stands. */
static void test_mpv_not_knowing_keeps_the_catalog_rate(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    answer(env, true);
    loaded(core, 0);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    test_env_free(env);
}

/* No mediaInfo: nothing is asked before the first frame (as before). */
static void test_no_catalog_rate_switches_at_the_first_frame_as_before(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_STARTING);
    loaded(core, FILM);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    test_env_free(env);
}

/* A catalog rate the display already matches, or switching turned off:
 * nothing early, and the first frame decides as before. */
static void test_a_matching_catalog_rate_or_switching_off_asks_nothing_early(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 60.0);
    play(core, 0);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    loaded(core, 60.0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);

    env = test_env_new();
    core = start_fps(env, "refresh_rate_switching = false", 23.976);
    play(core, 0);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    loaded(core, FILM);
    CHECK_INT(fake_display_count(&env->display, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

/* failed(): the first frame plays at the current rate, with no second try. */
static void test_a_failed_early_switch_plays_at_the_current_rate(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    answer(env, false);
    CHECK(!env->display.marker);
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    test_env_free(env);
}

/* Back before the first frame, with the early switch in flight or applied:
 * the original mode goes back. */
static void test_back_while_starting_puts_an_early_switch_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    press(core, BS_ACTION_BACK);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0); /* one request at a time */
    answer(env, true);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    answer(env, true);
    CHECK(env->display.current.refresh_hz == 60.0);
    CHECK(!env->display.marker);
    test_env_free(env);
}

/* The file doesn't open after an early switch: the message shows at the
 * original rate. */
static void test_a_file_that_fails_after_an_early_switch_puts_it_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, 23.976);
    play(core, 0);
    answer(env, true);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = BS_PLAYER_END_ERROR,
                                                     .text = "unrecognized file format"});
    CHECK_INT(phase(core), BS_PLAYBACK_MESSAGE);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* The press-to-picture model, with the real PC's numbers: mpv's first
 * frame 0.69 s after Play (libmpv's 287 ms first load in it), then, at
 * the first frame, 1.39 s to applied() (taken here as 1.0 s of Windows'
 * synchronous mode change and 0.39 s before it), then the 5.5 s Settle
 * hold: 0.69 + 1.39 + 5.5 = 7.58 s. Early, the switch is asked as the
 * file is: its 1.0 s blocks the loop, then libmpv loads and decodes inside
 * Settle, so 1.0 + 5.5 = 6.5 s (the start check's few ms aside). The fake
 * clock times both. */
static int64_t press_to_picture(bool early)
{
    test_env *env = test_env_new();
    bs_core *core = start_fps(env, NULL, early ? 23.976 : 0);
    int64_t t0 = env->clock.monotonic_ms;
    play(core, 0);
    if (early) {
        advance(env, 1000); /* the mode change, blocking the loop */
        answer(env, true);
        advance(env, 690); /* then libmpv loads and decodes, inside Settle */
        loaded(core, FILM);
    } else {
        advance(env, 690);
        loaded(core, FILM);
        advance(env, 1390);
        answer(env, true);
    }
    for (int guard = 0; guard < 20000 && phase(core) != BS_PLAYBACK_PLAYING; guard++)
        advance(env, 1);
    int64_t ms = env->clock.monotonic_ms - t0;
    CHECK_INT(unpaused(env), 1);
    test_env_free(env);
    return ms;
}

static void test_the_press_to_picture_model(void)
{
    int64_t late = press_to_picture(false), early = press_to_picture(true);
    CHECK_INT(late, 7580);
    CHECK_INT(early, 6500);
    fprintf(stderr, "# press to picture (model): at the first frame %lld ms, early %lld ms\n", (long long)late,
            (long long)early);
}

/* ---- The rate rules ---------------------------------------------------------- */

static void check_target(double display_hz, double fps, double expected, int line)
{
    double got = bs_display_switch_target(display_hz, fps);
    double diff = got - expected;
    CHECK_AT(diff < 0.0005 && diff > -0.0005, __FILE__, line, "target(%g Hz, %g fps) == %g, expected %g", display_hz,
             fps, got, expected);
}
#define TARGET(hz, fps, expected) check_target(hz, fps, expected, __LINE__)

static void test_the_best_matching_rate(void)
{
    TARGET(60, 23.976, 23.976);
    TARGET(60, 23.976023, 23.976);
    TARGET(60, 24, 24);
    TARGET(60, 25, 25);
    TARGET(60, 29.97, 29.97);
    TARGET(60, 50, 50);
    TARGET(60, 59.94, 59.94);
    TARGET(59.94, 60, 60);
    TARGET(24, 30, 60);        /* back to 60 for 30 fps */
    TARGET(60, 23.95, 23.976); /* a noisy estimate */
    TARGET(60, 24.03, 24);
    TARGET(48, 24, 0);         /* 2x */
    TARGET(60, 12, 0);         /* 5x */
    /* Already smooth: a whole multiple. */
    TARGET(60, 30, 0);
    TARGET(60, 60, 0);
    TARGET(50, 25, 0);
    TARGET(59.94, 29.97, 0);
    TARGET(23.976, 23.976023, 0);
    TARGET(120, 24, 0);
    /* Nothing fits, or nothing known. */
    TARGET(60, 48, 0);
    TARGET(60, 17.3, 0);
    TARGET(60, 0, 0);
    CHECK(bs_display_rate_matches(60, 30));
    CHECK(!bs_display_rate_matches(60, 59.94));
    CHECK(!bs_display_rate_matches(24, 23.976));
}

/* PB-8: the next candidate once rates are refused (the Display has no such
 * mode): another rate that plays the content evenly, else none. */
static void check_except(double display_hz, double fps, const double *refused, size_t n, double expected, int line)
{
    double got = bs_display_switch_target_except(display_hz, fps, refused, n);
    double diff = got - expected;
    CHECK_AT(diff < 0.0005 && diff > -0.0005, __FILE__, line, "target(%g Hz, %g fps, %zu refused) == %g, expected %g",
             display_hz, fps, n, got, expected);
}
#define EXCEPT(hz, fps, expected, ...)                                                                                 \
    do {                                                                                                               \
        const double refused_[] = {__VA_ARGS__};                                                                       \
        check_except(hz, fps, refused_, sizeof refused_ / sizeof refused_[0], expected, __LINE__);                     \
    } while (0)

static void test_the_next_rate_when_one_is_refused(void)
{
    CHECK(bs_display_switch_target_except(60, 25, NULL, 0) == bs_display_switch_target(60, 25));
    EXCEPT(60, 25, 50, 25);
    EXCEPT(60, 29.97, 59.94, 29.97);
    EXCEPT(60, 30000.0 / 1001.0, 60000.0 / 1001.0, 30000.0 / 1001.0);
    EXCEPT(60, 25, 0, 25, 50);              /* nothing else plays it evenly */
    EXCEPT(60, 23.976, 0, 23.976);          /* 47.952 isn't a rate */
    EXCEPT(60, 24, 0, 24);
    EXCEPT(24, 30, 0, 60);                  /* 60 for 30 fps; 30 isn't a rate */
    EXCEPT(60, 23.95, 0, 23.976);           /* a noisy estimate: only its nearest rate */
    EXCEPT(60, 25, 25, 59.94);              /* refusing an unrelated rate changes nothing */
}

static void test_the_delay_by_direction(void)
{
    bs_playback_config c = {.relock_delay_film_ms = 5500, .relock_delay_60_ms = 4500, .relock_delay_59_60_ms = 4000};
    CHECK_INT(bs_display_relock_delay_ms(60, FILM, &c), 5500);
    CHECK_INT(bs_display_relock_delay_ms(60, 24, &c), 5500);
    CHECK_INT(bs_display_relock_delay_ms(60, 25, &c), 5500);
    CHECK_INT(bs_display_relock_delay_ms(60, 50, &c), 5500);
    CHECK_INT(bs_display_relock_delay_ms(FILM, 60, &c), 4500);
    CHECK_INT(bs_display_relock_delay_ms(24, 59.94, &c), 4500);
    CHECK_INT(bs_display_relock_delay_ms(60, 59.94, &c), 4000);
    CHECK_INT(bs_display_relock_delay_ms(59.94, 60, &c), 4000);
    CHECK_INT(bs_display_longest_relock_ms(&c), 5500);
    c.relock_delay_60_ms = 30000; /* the most the config allows */
    CHECK_INT(bs_display_longest_relock_ms(&c), 30000);
    c.relock_delay_59_60_ms = 30001;
    CHECK_INT(bs_display_longest_relock_ms(&c), 30001);
    c.relock_delay_hdr_ms = 30002; /* counts only with hdr_switching */
    CHECK_INT(bs_display_longest_relock_ms(&c), 30001);
    c.hdr_switching = true;
    CHECK_INT(bs_display_longest_relock_ms(&c), 30002);
}

/* ---- Logging ------------------------------------------------------------------ */

/* Each line, with how many display requests had been made when it was
 * logged. */
static char log_buf[8192];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    const test_env *env = self;
    size_t n = strlen(log_buf);
    snprintf(log_buf + n, sizeof log_buf - n, "[%zu] %s\n", env->display.calls.count, message);
}

/* The switch is logged before it is asked for (on Windows the change runs
 * inside the request, about a second on winbox), and the answer says
 * how long it took; the same for putting the display back. */
static void test_the_switch_is_logged_before_it_is_asked_and_timed(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    log_buf[0] = 0;
    bs_log_set_sink(capture, env);
    play(core, 0);
    loaded(core, 23.976023);
    advance(env, 900);
    answer(env, true);
    advance(env, 5500);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    advance(env, 700);
    answer(env, true);
    bs_log_set_sink(NULL, NULL);
    CHECK_CONTAINS(log_buf, "[0] 23.976 fps: switching 3840x2160@60.000 Hz to 23.976 Hz\n");
    CHECK_CONTAINS(log_buf, "[1] applied 23.976 Hz in 900 ms; holding 5500 ms for the TV/AVR to re-lock\n");
    CHECK_CONTAINS(log_buf, "[1] putting the display back: 23.976 Hz to 60.000 Hz\n");
    CHECK_CONTAINS(log_buf, "[2] put back to 60.000 Hz in 700 ms\n");
    test_env_free(env);
}

/* Ticket 242: at the end of the film the display is no longer at the mode
 * we set (rc.3: Windows put it back to 60 Hz mid-film), and the line says
 * so instead of "60.000 Hz to 60.000 Hz". */
static void restore_line_after_a_change_under_us(const bs_display_mode *now, const char *want)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play(core, 0);
    loaded(core, 23.976023);
    answer(env, true);
    advance(env, 5500);
    env->display.current = *now; /* behind the core's back */
    log_buf[0] = 0;
    bs_log_set_sink(capture, env);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    bs_log_set_sink(NULL, NULL);
    CHECK_CONTAINS(log_buf, want);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

static void test_the_restore_line_says_when_the_display_is_already_back(void)
{
    restore_line_after_a_change_under_us(
        &(bs_display_mode){.width = 3840, .height = 2160, .refresh_hz = 60.0},
        "[1] putting the display back to 60.000 Hz (it is at 60.000 Hz already, not the 23.976 Hz we set)\n");
}

static void test_the_restore_line_says_when_the_display_is_at_another_rate(void)
{
    restore_line_after_a_change_under_us(
        &(bs_display_mode){.width = 3840, .height = 2160, .refresh_hz = 50.0},
        "[1] putting the display back to 60.000 Hz (it is at 50.000 Hz, not the 23.976 Hz we set)\n");
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests start on Movies */
    RUN(test_a_film_switches_holds_5_5_s_from_applied_then_starts_at_the_new_rate);
    RUN(test_no_answer_in_10_s_plays_at_the_current_rate);
    RUN(test_a_lost_answer_is_forgotten_and_the_next_play_does_not_wait_for_it);
    RUN(test_every_optional_port_member_may_be_null);
    RUN(test_a_failed_switch_of_a_stopped_session_lets_the_next_play_decide_at_once);
    RUN(test_seeking_works_after_the_hold_and_not_during_it);
    RUN(test_back_to_60_holds_4_5_s);
    RUN(test_between_59_94_and_60_holds_4_s);
    RUN(test_the_delays_come_from_the_config);
    RUN(test_the_hold_screen_carries_the_fanart_and_clearlogo);
    RUN(test_ok_during_the_hold_does_not_start_it);
    RUN(test_a_rate_that_already_matches_starts_at_once_at_the_current_rate);
    RUN(test_30_and_60_fps_on_a_60_hz_display_do_not_switch);
    RUN(test_switching_turned_off_plays_at_the_current_rate);
    RUN(test_a_backend_that_cannot_switch_plays_at_once_and_leaves_the_rate_to_mpv);
    RUN(test_an_unknown_frame_rate_plays_at_the_current_rate);
    RUN(test_a_switch_that_cannot_be_asked_for_plays_at_the_current_rate);
    RUN(test_a_rate_the_display_lacks_tries_the_next_that_plays_evenly);
    RUN(test_an_early_switch_also_tries_the_next_rate);
    RUN(test_failed_plays_at_once_at_the_current_rate_and_nothing_is_put_back);
    RUN(test_stopping_puts_the_original_mode_back);
    RUN(test_the_end_of_the_file_and_closing_also_put_it_back);
    RUN(test_back_during_the_hold_stops_and_puts_the_display_back);
    RUN(test_back_before_applied_puts_it_back_once_the_switch_is_answered);
    RUN(test_back_before_a_failed_switch_has_nothing_to_put_back);
    RUN(test_playing_again_while_the_restore_is_answered_waits_for_it);
    RUN(test_a_60_hz_film_right_after_a_restore_waits_for_the_re_lock);
    RUN(test_with_the_audio_wait_stopping_puts_it_back_once_the_audio_device_has_closed);
    RUN(test_with_the_audio_wait_a_long_pause_before_stopping_puts_it_back_at_once);
    RUN(test_with_the_audio_wait_back_during_the_hold_puts_it_back_at_once);
    RUN(test_with_the_audio_wait_playing_again_at_the_same_rate_keeps_the_mode);
    RUN(test_with_the_audio_wait_a_switch_right_after_a_film_holds_until_the_device_has_closed);
    RUN(test_with_the_audio_wait_closing_puts_it_back_at_once);
    RUN(test_with_release_every_switch_waits_for_the_player_to_close_the_audio_device);
    RUN(test_with_release_stopping_puts_it_back_as_soon_as_the_audio_device_has_closed);
    RUN(test_with_release_a_player_that_cannot_close_it_falls_back_to_the_timer);
    RUN(test_with_release_no_answer_goes_ahead_after_the_cap);
    RUN(test_with_release_the_early_switch_waits_for_the_answer);
    RUN(test_with_release_a_first_frame_before_the_answer_holds_for_it);
    RUN(test_with_release_a_switch_right_after_a_film_waits_for_the_answer);
    RUN(test_with_release_an_answer_after_audio_played_again_is_ignored);
    RUN(test_with_release_a_stale_ask_with_no_answer_also_waits_for_the_timer);
    RUN(test_with_release_closing_mid_release_puts_it_back_at_once);
    RUN(test_with_release_back_while_the_early_switch_waits_switches_nothing);
    RUN(test_a_catalog_frame_rate_switches_before_the_first_frame);
    RUN(test_an_hdr_film_turns_hdr_on_with_the_rate_and_back);
    RUN(test_hdr_already_on_or_switching_off_asks_no_hdr);
    RUN(test_hdr_switches_alone_when_the_rate_stays);
    RUN(test_hdr_turned_on_by_hand_stays_on_at_the_restore);
    RUN(test_sdr_films_and_titles_with_hdr_off_ask_no_hdr);
    RUN(test_an_unknown_range_turns_hdr_on_at_the_first_frame);
    RUN(test_a_window_that_cant_send_hdr_turns_it_back_off_and_not_again);
    RUN(test_the_first_frame_before_the_early_answer_holds_for_it);
    RUN(test_a_first_frame_after_settle_starts_at_once);
    RUN(test_mpv_disagreeing_switches_again);
    RUN(test_mpv_disagreeing_before_the_answer_switches_again_after_it);
    RUN(test_mpv_wanting_the_original_rate_puts_it_back);
    RUN(test_mpv_not_knowing_keeps_the_catalog_rate);
    RUN(test_no_catalog_rate_switches_at_the_first_frame_as_before);
    RUN(test_a_matching_catalog_rate_or_switching_off_asks_nothing_early);
    RUN(test_a_failed_early_switch_plays_at_the_current_rate);
    RUN(test_back_while_starting_puts_an_early_switch_back);
    RUN(test_a_file_that_fails_after_an_early_switch_puts_it_back);
    RUN(test_the_press_to_picture_model);
    RUN(test_the_switch_is_logged_before_it_is_asked_and_timed);
    RUN(test_the_restore_line_says_when_the_display_is_already_back);
    RUN(test_the_restore_line_says_when_the_display_is_at_another_rate);
    RUN(test_the_best_matching_rate);
    RUN(test_the_next_rate_when_one_is_refused);
    RUN(test_the_delay_by_direction);
    return test_report();
}
