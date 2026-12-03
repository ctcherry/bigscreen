/* Display loss (Windows ticket 17; spec module 14 and its Testing
 * Decisions): the TV going away and coming back, through the fake Display
 * port, which reports gone and back by name and keeps the marker as the
 * adapter does. Timing is the fake Clock's.
 *   - loss mid-playback pauses, ends the switch and keeps the marker;
 *   - the backstop runs on return, restoring or deleting the marker;
 *   - play after return re-switches with Settle;
 *   - removals during a switch, a restore or Settle are ignored;
 *   - the 2 s grace, with a re-switch if the mode was lost inside it;
 *   - loss away from playback only hides the window;
 *   - late answers are ignored;
 *   - the mode changed under us, with the Display there all along (ticket
 *     241): switched again with the same hold, after Settle, at most twice;
 *   - a switch again pauses before it asks, and the film stays paused
 *     after its hold until Play (ticket 260). */
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/log.h"
#include "core/tunables.h"
#include "harness.h"

#define FILM 24000.0 / 1001.0
#define NO_ROW -2

static const bs_display_mode DESKTOP = {.width = 3840, .height = 2160, .refresh_hz = 60.0};
static const bs_display_mode FILM_MODE = {.width = 3840, .height = 2160, .refresh_hz = 23.976};

/* ---- Driving it ------------------------------------------------------------ */

static bs_core *start(test_env *env)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config,
                              env->share_dir);
    const bs_config_result *r = test_env_load_config(env, toml);
    CHECK(r->config != NULL);
    free(toml);
    fake_movie movies[] = {
        {.tmdb = 1001, .title = "Alien", .year = 1979, .file = "/movies/alien.mkv",
         .date_added = "2026-01-01T00:00:00Z"},
    };
    test_env_write(env, "share/alien.mkv", "not really a video", 0644);
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = test_env_start(env);
    bs_core_tick(core); /* the startup sync */
    return core;
}

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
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

static void loaded(bs_core *core, double fps)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = 7000});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 2160, .fps = fps});
}

static void time_pos(bs_core *core, double s)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = s});
}

static void answer(test_env *env, bool applied) { fake_display_answer(&env->display, env->core, applied); }
static void gone(test_env *env) { fake_display_gone(&env->display, env->core); }
static void back(test_env *env, const bs_display_mode *at) { fake_display_back(&env->display, env->core, at); }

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

static int64_t resume_of(test_env *env, const char *key)
{
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL);
    free(path);
    int64_t out = NO_ROW;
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

/* ---- Loss mid-playback --------------------------------------------------------- */

static void test_loss_mid_playback_pauses_ends_the_switch_and_keeps_the_marker(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    CHECK_INT(resume_of(env, "tmdb:1001"), NO_ROW);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS - 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING); /* the grace */
    CHECK(!hidden(core));
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK(model(core)->playback.overlay);
    CHECK(resume_of(env, "tmdb:1001") > 0); /* saved as on any pause */
    CHECK(hidden(core));
    CHECK(env->display.marker);
    CHECK_INT(calls(env, "restore"), 0);
    CHECK_INT(calls(env, "forget"), 0); /* nothing was in flight */
    /* The switch is over: stopping asks for no restore against the
     * missing Display, nor does closing. */
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_OFF);
    test_env_stop(env);
    CHECK_INT(calls(env, "restore"), 0);
    CHECK(env->display.marker);
    test_env_free(env);
}

/* ---- Coming back -------------------------------------------------------------------- */

static void test_the_backstop_runs_on_return_and_restores_the_marker(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    CHECK(hidden(core));
    back(env, NULL); /* the TV came back still at 23.976 */
    CHECK_STR(fake_display_last(&env->display), "backstop restore 3840x2160@60");
    CHECK(env->display.current.refresh_hz == 60.0);
    CHECK(!env->display.marker);
    CHECK(!hidden(core)); /* draws again */
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(model(core)->playback.overlay);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    /* Still paused, a while later: nothing starts by itself. */
    advance(env, 10000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(player(env, "pause no"), 1);
    test_env_free(env);
}

static void test_the_backstop_deletes_the_marker_when_already_at_that_mode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    back(env, &DESKTOP); /* it forgot the switched mode */
    CHECK_STR(fake_display_last(&env->display), "backstop already");
    CHECK(!env->display.marker);
    CHECK_INT(calls(env, "restore"), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    test_env_free(env);
}

/* The overlay comes back undimmed even after the burn-in dim set in
 * while the TV was off. */
static void test_the_overlay_shows_on_return_after_a_long_absence(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS + BS_BURN_IN_DIM_MS + 1000);
    CHECK(model(core)->playback.dimmed);
    back(env, &DESKTOP);
    CHECK(!model(core)->playback.dimmed);
    CHECK(model(core)->playback.overlay);
    test_env_free(env);
}

/* ---- Play after return ------------------------------------------------------------------ */

static void test_play_after_return_switches_again_with_settle(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    back(env, NULL); /* restored to 60 */
    CHECK_INT(calls(env, "switch"), 1);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(calls(env, "switch"), 2);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK(env->display.marker); /* written again before the switch */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(player(env, "pause no"), 1); /* still only the first start */
    answer(env, true);
    advance(env, 5400);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD); /* the Settle hold */
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    size_t n = env->player.commands.count;
    CHECK_STR(env->player.commands.items[n - 2], "display-fps-override 23.976");
    CHECK_STR(env->player.commands.items[n - 1], "pause no");
    /* And the end of the session puts the desktop back as usual. */
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* A pause and resume with no loss doesn't touch the display. */
static void test_an_ordinary_pause_and_play_does_not_switch_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(calls(env, ""), 1);
    test_env_free(env);
}

/* ---- Removals during a switch or its Settle hold --------------------------------------------- */

static void test_a_removal_during_a_switch_in_flight_is_ignored(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    play(core);
    loaded(core, FILM);
    gone(env); /* the TV blips while re-locking */
    advance(env, 3000);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK(!hidden(core));
    back(env, NULL);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(calls(env, "forget"), 0);
    CHECK_INT(calls(env, "switch"), 1);
    test_env_free(env);
}

static void test_a_removal_during_the_settle_hold_is_ignored(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    play(core);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 1000);
    gone(env);
    advance(env, 3000); /* longer than the grace, inside the 5.5 s Settle */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK(!hidden(core));
    back(env, NULL); /* at the switched mode */
    advance(env, 1500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(calls(env, ""), 1);
    test_env_free(env);
}

/* Still gone once the Settle is over: then it is a real loss, counted
 * after the grace from there. */
/* PB-13: the TV blips on the way back to 60 Hz, before the restore is
 * answered. As during a switch, the removal waits for the restore's
 * Settle, and only then does the grace start. */
static void test_a_removal_during_a_restore_in_flight_is_ignored(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    gone(env); /* before the compositor's applied() */
    advance(env, 300);
    answer(env, true); /* Settle: 4.5 s from here */
    advance(env, 2500);
    CHECK(!hidden(core));
    advance(env, 2000 + BS_DISPLAY_LOSS_GRACE_MS - 100); /* Settle over, then the grace */
    CHECK(!hidden(core));
    advance(env, 100);
    CHECK(hidden(core));
    test_env_free(env);
}

/* PB-13: the grace is already running when a restore is asked (the
 * removal is reported while the Display still answers). Its answer starts
 * Settle, and the grace goes back to waiting for it. */
static void test_a_grace_running_when_a_restore_is_answered_waits_for_its_settle(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    advance(env, 1000); /* past Settle */
    bs_core_on_display_gone(core, env->display.name);
    advance(env, 500);
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    advance(env, 300);
    answer(env, true); /* Settle: 4.5 s from here */
    advance(env, 1500); /* 2.3 s after the removal */
    CHECK(!hidden(core));
    advance(env, 3000 + BS_DISPLAY_LOSS_GRACE_MS - 100);
    CHECK(!hidden(core));
    advance(env, 100);
    CHECK(hidden(core));
    test_env_free(env);
}

static void test_still_gone_after_the_settle_counts_after_the_grace(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    play(core);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 1000);
    gone(env);
    advance(env, 4500); /* the Settle ends: it plays on, the grace starts */
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS - 100);
    CHECK(!hidden(core));
    advance(env, 100);
    CHECK(hidden(core));
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(env->display.marker);
    test_env_free(env);
}

/* ---- The grace ------------------------------------------------------------------------------- */

static void test_back_inside_the_grace_at_the_switched_mode_changes_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    gone(env);
    advance(env, 1500);
    back(env, NULL);
    advance(env, 5000);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK(!hidden(core));
    CHECK_INT(calls(env, ""), 1);
    CHECK_INT(player(env, "pause yes"), 0);
    test_env_free(env);
}

static void test_back_inside_the_grace_at_another_mode_switches_again_and_holds(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    gone(env);
    advance(env, 1500);
    back(env, &DESKTOP); /* came back at 60 */
    CHECK_INT(calls(env, "switch"), 2);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK(!hidden(core));
    /* A blip during the re-switch is ignored too. */
    gone(env);
    advance(env, 2500);
    back(env, &DESKTOP);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    answer(env, true);
    advance(env, 5400);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* stays paused until Play (ticket 260) */
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    CHECK(env->display.current.refresh_hz > FILM_MODE.refresh_hz - 0.001 &&
          env->display.current.refresh_hz < FILM_MODE.refresh_hz + 0.001);
    test_env_free(env);
}

static void test_a_re_switch_while_paused_stays_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    gone(env);
    advance(env, 1000);
    back(env, &DESKTOP);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(player(env, "pause no"), 1); /* only the first start */
    test_env_free(env);
}

/* ---- Away from playback ------------------------------------------------------------------------ */

/* PB-11: Right is down when the TV comes back at another mode; its
 * release comes during the re-switch hold, which takes every key. The
 * held key is let go when the hold starts, so no scrub runs by itself
 * after it. */
static void test_a_key_held_into_a_re_switch_hold_does_not_scrub_after_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    advance(env, 1000);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT, .phase = BS_ACTION_PRESS});
    gone(env);
    advance(env, 200);
    back(env, &DESKTOP); /* inside the grace, at 60 Hz: switch again and hold */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT, .phase = BS_ACTION_RELEASE});
    answer(env, true);
    advance(env, 5600);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* until Play (ticket 260) */
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, 5000);
    CHECK(!model(core)->playback.scrubbing);
    CHECK_INT(model(core)->playback.preview_ms, -1);
    CHECK_INT(player(env, "seek"), 0);
    test_env_free(env);
}

/* PB-11: the same for Shift: let go during the hold, a tap after it seeks
 * 10 s, not 60. */
static void test_shift_held_into_a_re_switch_hold_is_let_go(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    advance(env, 1000);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_FAST_MODIFIER, .phase = BS_ACTION_PRESS});
    gone(env);
    advance(env, 200);
    back(env, &DESKTOP);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_FAST_MODIFIER, .phase = BS_ACTION_RELEASE});
    answer(env, true);
    advance(env, 5600);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* until Play (ticket 260) */
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT, .phase = BS_ACTION_PRESS});
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT, .phase = BS_ACTION_RELEASE});
    CHECK_STR(fake_player_last(&env->player, "seek"), "seek 1210 exact");
    test_env_free(env);
}

static void test_a_loss_away_from_playback_only_hides_the_window(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    bs_screen_kind top = bs_model_top(model(core))->kind;
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS - 100);
    CHECK(!hidden(core));
    advance(env, 100);
    CHECK(hidden(core));
    CHECK_INT(bs_model_top(model(core))->kind, top);
    CHECK_INT(env->player.commands.count, 0);
    CHECK_INT(calls(env, ""), 0);
    back(env, NULL);
    CHECK(!hidden(core));
    CHECK_STR(fake_display_last(&env->display), "backstop none");
    test_env_free(env);
}

/* Play while the Display is lost: the first frame stays paused, nothing is
 * switched; play once it is back switches then. */
static void test_a_film_started_while_the_display_is_lost_waits_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    play(core);
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(calls(env, "switch"), 0);
    CHECK_INT(player(env, "pause no"), 0);
    back(env, NULL);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

/* ---- Late answers ------------------------------------------------------------------------------ */

/* The next film waits on the last one's restore; the Display goes. The
 * removal is ignored while the restore is in flight (PB-13); with no
 * answer the hold's timeout forgets the restore (PB-12) and starts the
 * film, the grace runs, and the loss pauses it. The answer, when it
 * comes, changes nothing. */
static void test_late_answers_are_ignored_and_playback_stays_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    press(core, BS_ACTION_STOP); /* restore asked */
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    play(core);
    loaded(core, FILM);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD); /* waiting for the restore */
    gone(env);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK(!hidden(core));
    advance(env, BS_DISPLAY_ANSWER_TIMEOUT_MS - BS_DISPLAY_LOSS_GRACE_MS);
    CHECK_STR(fake_display_last(&env->display), "forget");
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    advance(env, BS_DISPLAY_LOSS_GRACE_MS + 100); /* the grace starts at the next tick */
    CHECK(hidden(core));
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK(env->display.marker);
    size_t before = env->display.calls.count;
    answer(env, true); /* the restore's answer, late */
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(env->display.calls.count, before); /* no switch asked for it */
    advance(env, BS_DISPLAY_ANSWER_TIMEOUT_MS);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    test_env_free(env);
}

/* ---- Logging ------------------------------------------------------------------------------------ */

static char log_buf[4096];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    size_t n = strlen(log_buf);
    snprintf(log_buf + n, sizeof log_buf - n, "%s\n", message);
}

static void test_gone_and_back_log_the_name_and_the_time_in_ms(void)
{
    test_env *env = test_env_new();
    start(env);
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    int64_t at = env->clock.monotonic_ms;
    char *want_gone = bs_xasprintf("Display gone: HDMI-A-1 at %lld ms", (long long)at);
    char *want_back = bs_xasprintf("Display back: HDMI-A-1 at %lld ms, after 300 ms", (long long)at + 300);
    gone(env);
    advance(env, 300);
    back(env, NULL);
    bs_log_set_sink(NULL, NULL);
    CHECK_CONTAINS(log_buf, want_gone);
    CHECK_CONTAINS(log_buf, want_back);
    free(want_gone);
    free(want_back);
    test_env_free(env);
}

/* ---- The mode changed under us (ticket 241) ---------------------------------------- */

static void mode_changed(test_env *env, const bs_display_mode *mode)
{
    fake_display_mode_changed(&env->display, env->core, mode);
}

static bool at_film_rate(test_env *env)
{
    double hz = env->display.current.refresh_hz;
    return hz > FILM_MODE.refresh_hz - 0.001 && hz < FILM_MODE.refresh_hz + 0.001;
}

/* The rc.3 film: the TV went off behind the AVR and came back on, and
 * Windows put the output back to 60 Hz with the Display present all along.
 * The switch is asked again, playback holds paused for the answer and
 * Settle, then stays paused at the film rate until Play (ticket 260). */
static void test_a_mode_changed_under_us_switches_again_and_holds(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    mode_changed(env, &DESKTOP);
    bs_log_set_sink(NULL, NULL);
    CHECK_CONTAINS(log_buf, "HDMI-A-1 is at 60.000 Hz, not 23.976 Hz (the mode changed under us): switching again");
    CHECK_INT(calls(env, "switch"), 2);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    advance(env, 3000);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD); /* waiting for the answer */
    answer(env, true);
    advance(env, 5400);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD); /* Settle */
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    CHECK(at_film_rate(env));
    CHECK_INT(calls(env, "switch"), 2); /* one re-switch for one change */
    test_env_free(env);
}

static void test_a_mode_change_to_the_rate_we_set_does_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    mode_changed(env, &FILM_MODE);
    advance(env, 10000);
    CHECK_INT(calls(env, ""), 1);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause yes"), 0);
    test_env_free(env);
}

/* Windows re-detecting the Display while it re-locks after our own switch:
 * the check waits for Settle to be over, then switches again. */
static void test_a_mode_change_during_settle_is_checked_once_settle_is_over(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    play(core);
    loaded(core, FILM);
    answer(env, true);
    advance(env, 2000);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD); /* Settle after the play-start switch */
    mode_changed(env, &DESKTOP);
    CHECK_INT(calls(env, "switch"), 1);
    advance(env, 3400);
    CHECK_INT(calls(env, "switch"), 1); /* still settling */
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 100);
    CHECK_INT(calls(env, "switch"), 2);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(player(env, "pause no"), 0); /* nothing started on the wrong rate */
    answer(env, true);
    advance(env, 5400);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(player(env, "pause no"), 1);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    CHECK(at_film_rate(env));
    test_env_free(env);
}

/* Never fight the system: two re-switches per file, then the mode stays
 * and mpv is told the rate it really runs at. */
static void test_a_third_change_leaves_the_mode_and_tells_mpv(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    for (int i = 0; i < 2; i++) {
        mode_changed(env, &DESKTOP);
        CHECK_INT(calls(env, "switch"), (size_t)(2 + i));
        answer(env, true);
        advance(env, 5500);
        CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* until Play (ticket 260) */
        press(core, BS_ACTION_PLAY_PAUSE);
        CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    }
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    mode_changed(env, &DESKTOP);
    bs_log_set_sink(NULL, NULL);
    CHECK_INT(calls(env, "switch"), 3);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    CHECK_CONTAINS(log_buf, "it stays as the system set it");
    /* The end of the session still puts the desktop mode back. */
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* No switch of ours in force: a mode change is the Household's or the
 * system's, and left alone. */
static void test_a_mode_change_with_no_switch_does_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    play(core);
    loaded(core, 60.0); /* matches: no switch */
    advance(env, 100);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    mode_changed(env, &FILM_MODE);
    advance(env, 10000);
    CHECK_INT(calls(env, ""), 0);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    /* Nor between films. */
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    mode_changed(env, &DESKTOP);
    advance(env, 10000);
    CHECK_INT(calls(env, ""), 0);
    test_env_free(env);
}

/* Paused long enough to dim, then the mode changes: after the hold it is
 * still paused, with the overlay up and undimmed as after any hold (ticket
 * 260), and nothing more was asked of mpv's pause. */
static void test_a_mode_change_while_paused_stays_paused_after_the_hold(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    advance(env, BS_BURN_IN_DIM_MS + 1000);
    CHECK(model(core)->playback.dimmed);
    size_t pauses = player(env, "pause");
    mode_changed(env, &DESKTOP);
    CHECK_INT(calls(env, "switch"), 2);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    CHECK_INT(player(env, "pause"), pauses); /* already paused: no second pause asked */
    answer(env, true);
    advance(env, 5500);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_INT(player(env, "pause no"), 1); /* only the first start */
    CHECK(model(core)->playback.overlay);
    CHECK(!model(core)->playback.dimmed);
    test_env_free(env);
}

/* ---- A switch again pauses first, and stays paused (ticket 260) -------------------- */

/* The index in `order` of the first entry equal to `want`, or -1. */
static int index_of(const bs_ptr_list *order, const char *want)
{
    for (size_t i = 0; i < order->count; i++)
        if (strcmp(order->items[i], want) == 0)
            return (int)i;
    return -1;
}

/* winbox, rc.1: Windows' switch blocks inside the request for about a
 * second, so the film has to be paused before it is asked, not after. Both
 * ways in: the mode changed under us, and the Display back at another
 * mode inside the grace. */
static void test_a_switch_again_pauses_before_it_asks(void)
{
    for (int way = 0; way < 2; way++) {
        test_env *env = test_env_new();
        bs_core *core = start(env);
        playing_switched(env);
        bs_ptr_list order = {0};
        env->player.order = &order;
        env->display.order = &order;
        if (way == 0) {
            mode_changed(env, &DESKTOP);
        } else {
            gone(env);
            advance(env, 500);
            back(env, &DESKTOP);
        }
        CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
        int pause = index_of(&order, "player pause yes");
        int ask = index_of(&order, "display switch 3840x2160@23.976");
        CHECK(pause >= 0);
        CHECK(ask >= 0);
        CHECK(pause < ask);
        env->player.order = NULL;
        env->display.order = NULL;
        bs_ptr_list_clear(&order, free);
        test_env_free(env);
    }
}

/* winbox, rc.1: the hold's end played the film on with the TV still
 * off. Now it stays paused with the overlay up, mpv told the rate, and
 * Play resumes it with nothing more asked of the Display. */
static void test_after_the_hold_the_film_stays_paused_until_play(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    mode_changed(env, &DESKTOP);
    CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
    answer(env, true);
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    advance(env, 5500);
    bs_log_set_sink(NULL, NULL);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_CONTAINS(log_buf, "the re-switch hold is over: stays paused until Play");
    CHECK(strstr(log_buf, "playing ") == NULL);
    CHECK_INT(player(env, "pause no"), 1); /* only the first start */
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 23.976");
    CHECK(model(core)->playback.overlay);
    CHECK(!model(core)->playback.dimmed);
    size_t asked = calls(env, "");
    advance(env, 20000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause no");
    CHECK_INT(calls(env, ""), asked); /* the hold already put the rate back */
    test_env_free(env);
}

/* The Display can't be asked: the film paused before asking stays paused
 * until Play, with no hold; Play resumes it at the rate there is. */
static void test_a_switch_again_that_cant_be_asked_stays_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    env->display.refuse = true;
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    mode_changed(env, &DESKTOP);
    bs_log_set_sink(NULL, NULL);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK_CONTAINS(log_buf, "couldn't be asked for again: stays paused until Play");
    CHECK(model(core)->playback.overlay);
    advance(env, BS_DISPLAY_ANSWER_TIMEOUT_MS + 6000);
    CHECK_INT(phase(core), BS_PLAYBACK_PAUSED); /* no hold to end */
    env->display.refuse = false;
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
    CHECK_INT(calls(env, "switch"), 1);
    test_env_free(env);
}

/* A failed ask counts toward BS_DISPLAY_MODE_RESWITCH_MAX: each one paused
 * the film, and the limit caps how often a film is interrupted. */
static void test_a_switch_again_that_cant_be_asked_counts_toward_the_limit(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    playing_switched(env);
    env->display.refuse = true;
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    for (int i = 0; i < BS_DISPLAY_MODE_RESWITCH_MAX; i++) {
        mode_changed(env, &DESKTOP);
        CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
        press(core, BS_ACTION_PLAY_PAUSE);
        CHECK_INT(phase(core), BS_PLAYBACK_PLAYING);
        mode_changed(env, &FILM_MODE); /* back at ours meanwhile: nothing to do */
    }
    size_t pauses = player(env, "pause yes");
    mode_changed(env, &DESKTOP);
    bs_log_set_sink(NULL, NULL);
    CHECK_CONTAINS(log_buf, "it stays as the system set it");
    CHECK_INT(phase(core), BS_PLAYBACK_PLAYING); /* not paused for an ask past the limit */
    CHECK_INT(player(env, "pause yes"), pauses);
    CHECK_STR(fake_player_last(&env->player, "display-fps-override"), "display-fps-override 60");
    test_env_free(env);
}

/* A re-switch with no answer in time, or a failed answer: the line says it
 * stays paused, and it does. */
static void test_a_switch_again_unanswered_or_failed_stays_paused(void)
{
    for (int failed = 0; failed < 2; failed++) {
        test_env *env = test_env_new();
        bs_core *core = start(env);
        playing_switched(env);
        mode_changed(env, &DESKTOP);
        CHECK_INT(phase(core), BS_PLAYBACK_HOLD);
        log_buf[0] = 0;
        bs_log_set_sink(capture, NULL);
        if (failed)
            answer(env, false);
        else
            advance(env, BS_DISPLAY_ANSWER_TIMEOUT_MS);
        advance(env, 100);
        bs_log_set_sink(NULL, NULL);
        CHECK_INT(phase(core), BS_PLAYBACK_PAUSED);
        CHECK_INT(player(env, "pause no"), 1);
        CHECK(strstr(log_buf, "playing at") == NULL);
        CHECK(strstr(log_buf, "playing ") == NULL);
        CHECK_CONTAINS(log_buf, failed ? "couldn't switch to 23.976 Hz" : "no answer from the compositor");
        CHECK_CONTAINS(log_buf, "stays paused until Play");
        test_env_free(env);
    }
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* these tests start on Movies */
    RUN(test_loss_mid_playback_pauses_ends_the_switch_and_keeps_the_marker);
    RUN(test_the_backstop_runs_on_return_and_restores_the_marker);
    RUN(test_the_backstop_deletes_the_marker_when_already_at_that_mode);
    RUN(test_the_overlay_shows_on_return_after_a_long_absence);
    RUN(test_play_after_return_switches_again_with_settle);
    RUN(test_an_ordinary_pause_and_play_does_not_switch_again);
    RUN(test_a_removal_during_a_switch_in_flight_is_ignored);
    RUN(test_a_removal_during_the_settle_hold_is_ignored);
    RUN(test_a_removal_during_a_restore_in_flight_is_ignored);
    RUN(test_a_grace_running_when_a_restore_is_answered_waits_for_its_settle);
    RUN(test_still_gone_after_the_settle_counts_after_the_grace);
    RUN(test_back_inside_the_grace_at_the_switched_mode_changes_nothing);
    RUN(test_back_inside_the_grace_at_another_mode_switches_again_and_holds);
    RUN(test_a_re_switch_while_paused_stays_paused);
    RUN(test_a_key_held_into_a_re_switch_hold_does_not_scrub_after_it);
    RUN(test_shift_held_into_a_re_switch_hold_is_let_go);
    RUN(test_a_loss_away_from_playback_only_hides_the_window);
    RUN(test_a_film_started_while_the_display_is_lost_waits_paused);
    RUN(test_late_answers_are_ignored_and_playback_stays_paused);
    RUN(test_gone_and_back_log_the_name_and_the_time_in_ms);
    RUN(test_a_mode_changed_under_us_switches_again_and_holds);
    RUN(test_a_mode_change_to_the_rate_we_set_does_nothing);
    RUN(test_a_mode_change_during_settle_is_checked_once_settle_is_over);
    RUN(test_a_third_change_leaves_the_mode_and_tells_mpv);
    RUN(test_a_mode_change_with_no_switch_does_nothing);
    RUN(test_a_mode_change_while_paused_stays_paused_after_the_hold);
    RUN(test_a_switch_again_pauses_before_it_asks);
    RUN(test_after_the_hold_the_film_stays_paused_until_play);
    RUN(test_a_switch_again_that_cant_be_asked_stays_paused);
    RUN(test_a_switch_again_that_cant_be_asked_counts_toward_the_limit);
    RUN(test_a_switch_again_unanswered_or_failed_stays_paused);
    return test_report();
}
