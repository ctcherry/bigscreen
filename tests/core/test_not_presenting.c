/* Not presenting (UL-3, design D-loop decision 9): the loop tells the core
 * the output shows nothing (a stall, a hidden or minimised window) and
 * when it shows again. Driven like test_display_loss.c, through the fake
 * Display, Player and Clock:
 *   - a playing film pauses after the 5 s grace, as an ordinary pause;
 *   - no grace during a switch, a restore or their Settle;
 *   - presenting counts once it has lasted 1 s, and resumes nothing;
 *   - Play while still not presenting plays, once per stop;
 *   - an auto-started Episode waits, a film started while away comes up
 *     paused, one started by hand inside the grace plays;
 *   - with Display loss, whichever grace ends first pauses;
 *   - away from playback nothing changes. */
#include "series_helpers.h"

#include <string.h>

#include "core/log.h"
#include "core/tunables.h"
#include "ui/loop_rules.h"

#define FILM 24000.0 / 1001.0
#define GRACE BS_NOT_PRESENTING_GRACE_MS
#define DURATION 2700.0 /* the Episodes: 45 min */

/* Tall Pines (tvdb 500): S1·E1 and S1·E2, with files. */
static const fake_episode pines_eps[] = {
    {1, 1, 5101, "Arrival", "2025-01-01T02:00:00Z", 51, NULL, 45},
    {1, 2, 5102, "Second Growth", "2025-01-08T02:00:00Z", 52, NULL, 45},
};
static fake_series library[] = {
    {.id = 1, .tvdb = 500, .title = "Tall Pines", .year = 2025, .episodes = pines_eps,
     .episode_count = sizeof pines_eps / sizeof pines_eps[0]},
};
#define PINES "tvdb:500"
#define EP(tvdb) "tvdb:500:ep:" #tvdb

/* ---- Driving it (test_display_loss.c's helpers) ------------------------------- */

static bs_core *start_with(test_env *env, bool series)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n",
                              test_minimal_config, env->share_dir, env->share_dir);
    const bs_config_result *r = test_env_load_config(env, toml);
    CHECK(r->config != NULL);
    free(toml);
    fake_movie movies[] = {
        {.tmdb = 1001, .title = "Alien", .year = 1979, .file = "/movies/alien.mkv",
         .date_added = "2026-01-01T00:00:00Z"},
    };
    test_env_write(env, "share/alien.mkv", "not really a video", 0644);
    fake_radarr_serve_movies(&env->http, movies, 1);
    if (series) {
        test_env_write(env, "share/Tall Pines/S01E01.mkv", "not really a video", 0644);
        test_env_write(env, "share/Tall Pines/S01E02.mkv", "not really a video", 0644);
        fake_sonarr_serve(&env->http, library, 1);
    }
    bs_core *core = test_env_start(env);
    bs_core_tick(core); /* the startup sync */
    return core;
}

static bs_core *start(test_env *env) { return start_with(env, false); }

static bs_playback_phase phase(bs_core *core) { return model(core)->playback.phase; }
static bool hidden(bs_core *core) { return model(core)->display_gone; }

static void advance(test_env *env, int64_t ms)
{
    /* In steps, so deadlines that fall inside run in order. */
    while (ms > 0) {
        int64_t step = ms < 100 ? ms : 100;
        fake_clock_advance(&env->clock, step);
        ms -= step;
        int64_t due = bs_core_next_deadline_ms(env->core);
        if (due >= 0 && env->clock.monotonic_ms >= due)
            bs_core_tick(env->core);
    }
}

static void play(bs_core *core)
{
    press(core, BS_ACTION_SELECT); /* the page */
    press(core, BS_ACTION_SELECT); /* Play */
}

static void loaded_at(bs_core *core, double duration, double fps)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = duration});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 2160, .fps = fps});
}

static void loaded(bs_core *core, double fps) { loaded_at(core, 7000, fps); }

static void time_pos(bs_core *core, double s)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = s});
}

static void eof(bs_core *core)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = BS_PLAYER_END_EOF});
}

static void answer(test_env *env, bool applied) { fake_display_answer(&env->display, env->core, applied); }
static void gone(test_env *env) { fake_display_gone(&env->display, env->core); }
static void back(test_env *env, const bs_display_mode *at) { fake_display_back(&env->display, env->core, at); }
static void stopped(test_env *env) { bs_core_on_not_presenting(env->core, "no frame callback"); }
static void shown(test_env *env) { bs_core_on_presenting(env->core); }

static size_t calls(test_env *env, const char *prefix) { return fake_display_count(&env->display, prefix); }
static size_t player(test_env *env, const char *prefix) { return fake_player_count(&env->player, prefix); }

/* Plays the film past its hold (switched to 23.976), 20 min in. */
static void playing_switched(test_env *env)
{
    play(env->core);
    loaded(env->core, FILM);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(env->core), BS_PLAYBACK_PLAYING);
    time_pos(env->core, 1200);
}

/* playing_switched, then paused by not presenting. */
static void paused_by_it(test_env *env)
{
    playing_switched(env);
    stopped(env);
    advance(env, GRACE);
    CHECK_INT(phase(env->core), BS_PLAYBACK_PAUSED);
}

static int64_t resume_of(test_env *env, const char *key)
{
    return state_int(env, "SELECT resume_ms FROM watch_state WHERE key = ?1", key);
}

/* An Episode of Tall Pines playing, from its Series page. */
static void episode_playing(test_env *env)
{
    CHECK(open_series(env->core, PINES));
    press(env->core, BS_ACTION_SELECT);
    loaded_at(env->core, DURATION, 0);
    CHECK_INT(phase(env->core), BS_PLAYBACK_PLAYING);
}

/* ---- The pause --------------------------------------------------------------- */

static void test_a_film_pauses_after_the_grace_and_saves_its_resume_point(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    CHECK_INT(resume_of(env, "tmdb:1001"), NO_ROW);
    stopped(env);
    advance(env, GRACE - 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK(model(core)->playback.overlay);
    CHECK(resume_of(env, "tmdb:1001") > 0);
    CHECK(!hidden(core));
    CHECK_INT(calls(env, "restore"), 0);
    CHECK(env->display.marker);
    test_env_free(env);
}

static void test_a_stall_shorter_than_the_grace_does_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    stopped(env);
    advance(env, 3000);
    shown(env);
    advance(env, 10000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause yes"), 0);
    test_env_free(env);
}

/* ---- Mode changes -------------------------------------------------------------- */

static void test_a_switch_in_flight_and_its_settle_do_not_count(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    play(core);
    loaded(core, FILM);
    CHECK_INT(calls(env, "switch"), 1);
    stopped(env); /* the TV re-locks, through the switch and its whole Settle */
    advance(env, 3000);
    answer(env, true); /* Settle: 5.5 s from here */
    advance(env, 5400);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING); /* on time, 8.5 s after the stall */
    advance(env, 500);
    shown(env);
    advance(env, 10000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause yes"), 0);
    test_env_free(env);
}

static void test_still_not_presenting_after_the_settle_pauses_a_grace_later(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    play(core);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 1000);
    stopped(env);
    advance(env, 4500); /* the Settle ends: it plays, and the grace starts */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, GRACE - 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    test_env_free(env);
}

/* The output stops while the last film's restore is in flight, and stays
 * stopped until the next film has started. The restore's Settle doesn't
 * count, and the next film's switch stops the grace that started after
 * it: the next film starts normally. (Counted from the stall, the grace
 * would have ended before that film's first frame, which would then come
 * up paused.) */
static void test_a_restore_in_flight_does_not_count(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    size_t paused_before = player(env, "pause yes"); /* "Stop watching?" paused it */
    stopped(env);
    advance(env, 300);
    answer(env, true); /* Settle: 4.5 s from here */
    advance(env, 5200);
    play(core);
    loaded(core, FILM);
    CHECK_INT(calls(env, "switch"), 2);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 500);
    shown(env);
    advance(env, 10000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause yes"), paused_before);
    CHECK_INT(player(env, "pause no"), 2);
    test_env_free(env);
}

/* ---- Presenting again ------------------------------------------------------------- */

static void test_presenting_again_stays_paused_with_the_overlay_undimmed(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    paused_by_it(env);
    advance(env, BS_BURN_IN_DIM_MS + 60000);
    CHECK(model(core)->playback.dimmed);
    shown(env);
    advance(env, 1000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    CHECK(!model(core)->playback.dimmed);
    CHECK_INT(player(env, "pause no"), 1); /* only the first start */
    test_env_free(env);
}

static void test_play_after_it_is_an_ordinary_resume(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    paused_by_it(env);
    shown(env);
    advance(env, 1000);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(calls(env, "switch"), 1);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause no");
    test_env_free(env);
}

static void test_play_while_still_not_presenting_plays_and_is_not_paused_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    paused_by_it(env);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 60000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause yes"), 1);
    test_env_free(env);
}

static void test_an_odd_frame_callback_does_not_restart_the_grace(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    stopped(env);
    advance(env, 2000);
    shown(env);
    advance(env, 300);
    stopped(env);
    advance(env, 2600); /* 4.9 s after the first */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    test_env_free(env);
}

static void test_presenting_for_a_second_ends_the_grace(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    stopped(env);
    advance(env, 4500);
    shown(env);
    advance(env, 60000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause yes"), 0);
    test_env_free(env);
}

/* ---- Episodes and starts ------------------------------------------------------------ */

static void test_auto_play_holds_the_next_episode_while_not_presenting(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, true);
    episode_playing(env);
    time_pos(core, DURATION - 1);
    stopped(env);
    advance(env, 1000);
    eof(core);
    CHECK_INT(fake_player_count(&env->player, "load "), 2); /* Auto-play */
    loaded_at(core, DURATION, 0);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(player(env, "pause no"), 1); /* only the first Episode */
    advance(env, GRACE - 1000 - 100);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    CHECK_STR(model(core)->playback.subject.key, EP(5102));
    CHECK_INT(player(env, "pause no"), 1);
    CHECK_INT(watched_of(env, EP(5101)), 1);
    CHECK_INT(resume_of(env, EP(5102)), NO_ROW);
    test_env_free(env);
}

static void test_a_blip_at_an_episodes_end_only_delays_the_next(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, true);
    episode_playing(env);
    time_pos(core, DURATION - 1);
    stopped(env);
    advance(env, 1000);
    eof(core);
    loaded_at(core, DURATION, 0);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 1000);
    shown(env); /* 2 s after the stall */
    advance(env, 900);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 10000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause no"), 2);
    CHECK_INT(player(env, "pause yes"), 0);
    test_env_free(env);
}

/* An Episode at the film rate (switched to 23.976, settled) ends while the
 * output isn't presenting: the next one, at the same rate, waits in HOLD
 * for presenting. Then the Display blips and comes back at 60 Hz inside the
 * loss grace, so the switch is asked again (ticket 233). */
static void next_episode_waits_then_reswitch(test_env *env)
{
    bs_core *core = env->core;
    CHECK(open_series(core, PINES));
    press(core, BS_ACTION_SELECT);
    loaded_at(core, DURATION, FILM);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    time_pos(core, DURATION - 1);
    stopped(env);
    advance(env, 1000);
    eof(core);
    CHECK_INT(fake_player_count(&env->player, "load "), 2); /* Auto-play */
    loaded_at(core, DURATION, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    size_t switches = calls(env, "switch");
    gone(env);
    advance(env, 1000);
    back(env, &(bs_display_mode){.width = 3840, .height = 2160, .refresh_hz = 60.0});
    CHECK_INT(calls(env, "switch"), switches + 1);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
}

static void test_presenting_back_during_a_reswitch_waits_for_its_answer_and_settle(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, true);
    next_episode_waits_then_reswitch(env);
    size_t pause_no = player(env, "pause no");
    shown(env);
    advance(env, 1000); /* presenting counts: the switch is still in flight */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(player(env, "pause no"), pause_no);
    answer(env, true);
    advance(env, 5400);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD); /* Settle */
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause no"), pause_no + 1);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    test_env_free(env);
}

static void test_presenting_back_during_a_reswitchs_settle_waits_for_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, true);
    next_episode_waits_then_reswitch(env);
    size_t pause_no = player(env, "pause no");
    answer(env, true);
    advance(env, 1000);
    shown(env);
    advance(env, 1000); /* presenting counts, 2 s into Settle */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(player(env, "pause no"), pause_no);
    advance(env, 3400);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause no"), pause_no + 1);
    test_env_free(env);
}

static void test_the_next_episode_countdown_stops_with_the_pause(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, true);
    CHECK(open_series(core, PINES));
    press(core, BS_ACTION_SELECT);
    bs_player_chapter list[] = {{0, "Opening Credits"}, {60, "Story"}, {2400, "End Credits"}};
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_CHAPTER_LIST, .chapters = list,
                                                     .chapter_count = 3});
    loaded_at(core, DURATION, 0);
    time_pos(core, 2400);
    CHECK(model(core)->playback.prompt);
    CHECK_INT(model(core)->playback.countdown_s, 10);
    stopped(env);
    advance(env, GRACE);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    int left = model(core)->playback.countdown_s;
    CHECK(left > 0 && left < 10);
    advance(env, 30000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_STR(model(core)->playback.subject.key, EP(5101));
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    CHECK_INT(model(core)->playback.countdown_s, left);
    test_env_free(env);
}

static void test_a_film_started_while_away_comes_up_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    stopped(env);
    advance(env, 60000);
    play(core);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 5500); /* the switch and its hold */
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    CHECK_INT(player(env, "pause no"), 0);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause no"), 1);
    advance(env, 60000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING); /* once per stop */
    test_env_free(env);
}

static void test_a_film_started_by_hand_inside_the_grace_plays_and_is_paused_by_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    stopped(env);
    advance(env, 1000);
    play(core);
    loaded(core, 0); /* the frame rate unknown: no switch */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause no"), 1);
    time_pos(core, 2);
    advance(env, GRACE - 1000 - 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    test_env_free(env);
}

/* ---- With Display loss -------------------------------------------------------------- */

static void test_with_display_loss_whichever_grace_ends_first_pauses(void)
{
    /* The loss's grace ends first; back, then shown. */
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    advance(env, 1000);
    stopped(env);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(hidden(core));
    advance(env, GRACE);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(player(env, "pause yes"), 1);
    back(env, NULL);
    shown(env);
    advance(env, 1000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    CHECK_INT(player(env, "pause no"), 1);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(calls(env, "switch"), 2); /* the loss's rule */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    test_env_free(env);

    /* Not presenting's grace ends first; shown, then back. */
    env = test_env_new();
    core = start(env);
    playing_switched(env);
    advance(env, 1000);
    stopped(env);
    advance(env, 4000);
    gone(env);
    advance(env, 1000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(!hidden(core));
    advance(env, 1000);
    CHECK(hidden(core));
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(player(env, "pause yes"), 1);
    shown(env);
    advance(env, 1000);
    back(env, NULL);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    CHECK(!hidden(core));
    CHECK_INT(player(env, "pause no"), 1);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(calls(env, "switch"), 2);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    test_env_free(env);
}

/* Rule 5 through the loss's resume: paused by the loss, the Display back,
 * the output still not presenting. Play runs the play-start switch and its
 * hold, and the film then plays: it isn't a first frame to keep paused. */
static void test_play_after_a_loss_while_still_not_presenting_plays(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    advance(env, 1000);
    stopped(env);
    gone(env);
    advance(env, GRACE + 1000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    back(env, NULL);
    advance(env, 10000); /* the backstop's Settle */
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(calls(env, "switch"), 2);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 60000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_not_presenting_alone_never_hides_the_window_or_forgets_the_switch(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    paused_by_it(env);
    advance(env, 60000);
    CHECK(!hidden(core));
    CHECK_INT(calls(env, "forget"), 0);
    CHECK_INT(calls(env, "restore"), 0);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(calls(env, "switch"), 1);
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60"); /* the switch was kept */
    test_env_free(env);
}

static void test_the_burn_in_stop_still_ends_the_paused_session_and_puts_the_display_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    paused_by_it(env);
    advance(env, BS_BURN_IN_STOP_MS + 1000);
    CHECK_INT(phase(core), BS_PLAYBACK_OFF);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    CHECK(resume_of(env, "tmdb:1001") > 0);
    test_env_free(env);
}

/* ---- Away from playback -------------------------------------------------------------- */

static void test_away_from_playback_nothing_changes(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    uint64_t revision = model(core)->revision;
    stopped(env);
    advance(env, GRACE + 1000);
    shown(env);
    advance(env, 2000);
    CHECK_INT(model(core)->revision, revision);
    CHECK_INT(env->player.commands.count, 0);
    CHECK_INT(calls(env, ""), 0);
    CHECK(!hidden(core));
    test_env_free(env);
}

/* ---- The loop's side (src/ui/loop.c's tell_presenting) ---------------------- */

/* One loop pass as loop.c makes it: the inputs it would gather, then
 * bs_loop_presenting and bs_loop_presenting_tell, and the core call they
 * pick. display_hidden is the core's own Display loss coming back. Returns
 * what was told. */
static bs_loop_tell loop_pass(test_env *env, bs_loop_told *told, bool window_hidden, bool stalled)
{
    bs_loop_inputs in = {.now_ms = (double)env->clock.monotonic_ms, .animations_end_ms = -1,
                         .hidden = window_hidden, .display_hidden = model(env->core)->display_gone,
                         .stalled = stalled, .core_ms = -1, .dev_ms = -1, .bench_ms = -1,
                         .devices_ms = -1, .window_check_ms = -1};
    bs_loop_tell tell = bs_loop_presenting_tell(told, bs_core_id(env->core), bs_loop_presenting(&in));
    if (tell == BS_LOOP_TELL_PRESENTING)
        bs_core_on_presenting(env->core);
    else if (tell == BS_LOOP_TELL_NOT_PRESENTING)
        bs_core_on_not_presenting(env->core, stalled ? "no frame callback" : "the window is minimised");
    return tell;
}

/* Passes every 100 ms for `ms`; counts the tells. */
static int loop_for(test_env *env, bs_loop_told *told, int64_t ms, bool window_hidden, bool stalled)
{
    int tells = 0;
    for (; ms > 0; ms -= 100) {
        tells += loop_pass(env, told, window_hidden, stalled) != BS_LOOP_TELL_NOTHING;
        advance(env, 100);
    }
    return tells;
}

static void test_the_loop_minimised_mid_film_pauses_it_and_restored_stays_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    bs_loop_told told = {0};
    playing_switched(env);
    CHECK_INT(loop_for(env, &told, 2000, false, false), 0); /* a new core starts out presenting */
    CHECK_INT(loop_for(env, &told, GRACE - 200, true, false), 1); /* minimised: told once */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    size_t resumes = player(env, "pause no"); /* the hold's end */
    CHECK_INT(loop_for(env, &told, 400, true, false), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(player(env, "pause yes"), 1);
    CHECK_INT(loop_for(env, &told, 1500, false, false), 1); /* restored */
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    CHECK_INT(player(env, "pause no"), resumes); /* nothing resumed */
    test_env_free(env);
}

/* Whether the allocator holds freed memory back (AddressSanitizer's
 * quarantine), so a new core never lands at the old core's address. */
#if defined(__SANITIZE_ADDRESS__)
#define FREED_MEMORY_HELD 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define FREED_MEMORY_HELD 1
#endif
#endif
#ifndef FREED_MEMORY_HELD
#define FREED_MEMORY_HELD 0
#endif

/* Try again while minimised (ticket 234): the old core closes before the
 * new one opens, as app_restart does, so the allocator may hand back the
 * same address. Tried again until it does (Codex R4A-2): each new core has
 * a new id and is told, and one of them at the old core's address must
 * come up, or an id taken from the address would go unnoticed. Without
 * reuse (AddressSanitizer's quarantine) that part is skipped, said so. */
static void test_a_new_core_is_told_even_at_the_old_cores_address(void)
{
    test_env *env = test_env_new();
    start(env);
    bs_loop_told told = {0};
    CHECK_INT(loop_for(env, &told, 500, true, false), 1); /* minimised: told once */
    bool reused = false;
    int tries = 0;
    for (; tries < 64 && !reused; tries++) {
        const void *old = env->core;
        uint64_t old_id = bs_core_id(env->core);
        test_env_start(env); /* Try again */
        reused = env->core == old;
        CHECK(bs_core_id(env->core) != old_id);
        CHECK_INT(loop_pass(env, &told, true, false), BS_LOOP_TELL_NOT_PRESENTING);
        CHECK_INT(loop_for(env, &told, 300, true, false), 0);
    }
    if (reused)
        fprintf(stderr, "the new core had the old core's address after %d tries\n", tries);
    else if (FREED_MEMORY_HELD)
        fprintf(stderr, "skipped: the address isn't reused under AddressSanitizer (%d tries)\n", tries);
    else
        CHECK_AT(reused, __FILE__, __LINE__, "no new core had the old core's address in %d tries", tries);
    test_env_free(env);
}

static void test_the_loop_reports_a_stall_but_not_the_cores_own_display_loss(void)
{
    /* The Display lost: the core hides the window itself (display_gone);
     * the loop tells it nothing, so only the loss's grace runs. */
    test_env *env = test_env_new();
    bs_core *core = start(env);
    bs_loop_told told = {0};
    playing_switched(env);
    loop_for(env, &told, 500, false, false);
    gone(env);
    CHECK_INT(loop_for(env, &told, 10000, false, false), 0);
    CHECK(hidden(core)); /* hidden by the loss's grace, and not reported */
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* by the loss */
    test_env_free(env);

    /* A stall: told once, paused after the grace. */
    env = test_env_new();
    core = start(env);
    told = (bs_loop_told){0};
    playing_switched(env);
    CHECK_INT(loop_for(env, &told, GRACE + 200, false, true), 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(player(env, "pause yes"), 1);
    test_env_free(env);
}

/* ---- Every pause and resume logs its reason (ticket 254) ---------------------- */

static char pb_log[16384];

static void pb_capture(void *self, bs_log_level level, const char *module, const char *message)
{
    if (strcmp(module, "playback") != 0)
        return;
    size_t n = strlen(pb_log);
    snprintf(pb_log + n, sizeof pb_log - n, "%s\n", message);
}

static void log_from_now(void)
{
    pb_log[0] = 0;
    bs_log_set_sink(pb_capture, NULL);
}

/* Lines that start with `prefix` and contain `reason`; and every line that
 * starts with `prefix`, so a pause logged twice is seen. */
static int lines(const char *prefix, const char *reason, int *all)
{
    int n = 0;
    *all = 0;
    for (const char *l = pb_log; *l;) {
        const char *end = strchr(l, '\n');
        size_t len = end ? (size_t)(end - l) : strlen(l);
        if (strncmp(l, prefix, strlen(prefix)) == 0) {
            (*all)++;
            char line[512];
            snprintf(line, sizeof line, "%.*s", (int)len, l);
            if (strstr(line, reason))
                n++;
        }
        l += len + (end ? 1 : 0);
    }
    return n;
}

/* Exactly one "paused " line, and it gives `reason`. */
#define PAUSED_FOR(reason)                                                                                             \
    do {                                                                                                               \
        int all_;                                                                                                      \
        CHECK_INT(lines("paused ", reason, &all_), 1);                                                                 \
        CHECK_INT(all_, 1);                                                                                            \
    } while (0)
#define PLAYING_AGAIN_FOR(reason)                                                                                      \
    do {                                                                                                               \
        int all_;                                                                                                      \
        CHECK_INT(lines("playing ", reason, &all_), 1);                                                                \
        CHECK_INT(all_, 1);                                                                                            \
    } while (0)

static void test_the_display_lost_mid_film_logs_its_pause(void)
{
    /* linuxbox's rc.3: the AVR powering on took the Display away past its
     * grace, and the film paused without saying why. */
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    log_from_now();
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    PAUSED_FOR(": the Display is gone (");
    test_env_free(env);
}

static void test_the_display_lost_at_the_first_frame_logs_its_pause(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    log_from_now();
    play(core);
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    PAUSED_FOR(": the Display is gone (HDMI-A-1), at the first frame; nothing switched");
    test_env_free(env);
}

static void test_the_display_back_at_another_rate_logs_its_pause_and_stays_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    log_from_now();
    gone(env);
    advance(env, 200);
    back(env, &(bs_display_mode){.width = 3840, .height = 2160, .refresh_hz = 60.0}); /* inside the grace: switch again and hold */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    PAUSED_FOR(": the Display came back at another rate: held for the switch again and its Settle");
    answer(env, true);
    advance(env, 5600);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* stays paused until Play (ticket 260) */
    int all;
    CHECK_INT(lines("playing ", "", &all), 0);
    PAUSED_FOR(": the Display came back at another rate"); /* still the one line */
    test_env_free(env);
}

/* Ticket 260: the mode changed with the Display there all along gives its
 * own reason, not "came back"; and the hold's end logs no second pause. */
static void test_the_mode_changed_under_us_logs_its_own_pause(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    log_from_now();
    fake_display_mode_changed(&env->display, core, &(bs_display_mode){.width = 3840, .height = 2160, .refresh_hz = 60.0});
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    PAUSED_FOR(": the Display's mode changed under us: held for the switch again and its Settle");
    CHECK(strstr(pb_log, "came back") == NULL);
    answer(env, true);
    advance(env, 5600);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    PAUSED_FOR(": the Display's mode changed under us");
    int all;
    CHECK_INT(lines("playing ", "", &all), 0);
    test_env_free(env);
}

static void test_not_presenting_logs_its_pause(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    log_from_now();
    stopped(env);
    advance(env, GRACE + 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    PAUSED_FOR(": nobody can see the picture (no frame callback)");
    test_env_free(env);

    /* A film started while away: paused at its first frame. */
    env = test_env_new();
    core = start(env);
    stopped(env);
    advance(env, 60000);
    log_from_now();
    play(core);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    PAUSED_FOR(": nobody can see the picture (no frame callback), at the first frame");
    test_env_free(env);
}

static void test_stop_watching_logs_its_pause_and_keep_watching_its_resume(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    log_from_now();
    press(core, BS_ACTION_BACK); /* the overlay is hidden: "Stop watching?" */
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    PAUSED_FOR(": Stop watching? asked");
    press(core, BS_ACTION_SELECT); /* Keep watching, focused */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    PLAYING_AGAIN_FOR(" again: Keep watching (Stop watching?)");
    test_env_free(env);
}

static void test_play_pause_and_the_players_own_pause_log_theirs(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    log_from_now();
    press(core, BS_ACTION_PLAY_PAUSE);
    PAUSED_FOR(": the Household pressed Play/Pause");
    press(core, BS_ACTION_PLAY_PAUSE);
    PLAYING_AGAIN_FOR(" again: the Household pressed Play/Pause");
    log_from_now();
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_PAUSE, .flag = true});
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    PAUSED_FOR(": the Player paused");
    /* The echo of the core's own pause logs nothing more. */
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_PAUSE, .flag = true});
    PAUSED_FOR(": the Player paused");
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* these tests start on Movies */
    RUN(test_a_film_pauses_after_the_grace_and_saves_its_resume_point);
    RUN(test_a_stall_shorter_than_the_grace_does_nothing);
    RUN(test_a_switch_in_flight_and_its_settle_do_not_count);
    RUN(test_still_not_presenting_after_the_settle_pauses_a_grace_later);
    RUN(test_a_restore_in_flight_does_not_count);
    RUN(test_presenting_again_stays_paused_with_the_overlay_undimmed);
    RUN(test_play_after_it_is_an_ordinary_resume);
    RUN(test_play_while_still_not_presenting_plays_and_is_not_paused_again);
    RUN(test_an_odd_frame_callback_does_not_restart_the_grace);
    RUN(test_presenting_for_a_second_ends_the_grace);
    RUN(test_auto_play_holds_the_next_episode_while_not_presenting);
    RUN(test_a_blip_at_an_episodes_end_only_delays_the_next);
    RUN(test_presenting_back_during_a_reswitch_waits_for_its_answer_and_settle);
    RUN(test_presenting_back_during_a_reswitchs_settle_waits_for_it);
    RUN(test_the_next_episode_countdown_stops_with_the_pause);
    RUN(test_a_film_started_while_away_comes_up_paused);
    RUN(test_a_film_started_by_hand_inside_the_grace_plays_and_is_paused_by_it);
    RUN(test_with_display_loss_whichever_grace_ends_first_pauses);
    RUN(test_play_after_a_loss_while_still_not_presenting_plays);
    RUN(test_not_presenting_alone_never_hides_the_window_or_forgets_the_switch);
    RUN(test_the_burn_in_stop_still_ends_the_paused_session_and_puts_the_display_back);
    RUN(test_away_from_playback_nothing_changes);
    RUN(test_the_loop_minimised_mid_film_pauses_it_and_restored_stays_paused);
    RUN(test_a_new_core_is_told_even_at_the_old_cores_address);
    RUN(test_the_loop_reports_a_stall_but_not_the_cores_own_display_loss);
    RUN(test_the_display_lost_mid_film_logs_its_pause);
    RUN(test_the_display_lost_at_the_first_frame_logs_its_pause);
    RUN(test_the_display_back_at_another_rate_logs_its_pause_and_stays_paused);
    RUN(test_the_mode_changed_under_us_logs_its_own_pause);
    RUN(test_not_presenting_logs_its_pause);
    RUN(test_stop_watching_logs_its_pause_and_keep_watching_its_resume);
    RUN(test_play_pause_and_the_players_own_pause_log_theirs);
    bs_log_set_sink(NULL, NULL);
    return test_report();
}
