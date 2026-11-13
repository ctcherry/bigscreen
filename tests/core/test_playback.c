/* Playing a Movie (ticket 09): Play through Path Mapping, the paused load
 * and unpause, Resume 5 s back and Play from start, Resume Point saves (the
 * 10 s cadence, pause, stop) with the 2 min / 5% minimum, the watched
 * threshold, start failures leaving Watch State untouched, and focus coming
 * back to the button playback started from. Actions, scripted Player events
 * and Clock advances in; the Player's commands, the Screen Model and
 * state.db out. Resume Points are made by playing, never seeded. */
#include <errno.h>
#include <math.h>
#include <sqlite3.h>
#include <stdlib.h>

#include "../test.h"
#include "core/log.h"
#include "core/tunables.h"
#include "harness.h"

#define NO_ROW (-2)
#define MIN_MS 60000LL
#define HOUR_MS 3600000LL

/* ---- Driving it ------------------------------------------------------------ */

/* The config: the minimal one, plus a rule mapping Radarr's /movies to the
 * stand-in share, and `extra` top-level keys. */
static void load_config(test_env *env, const char *extra)
{
    char *toml = bs_xasprintf("%s%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", extra ? extra : "",
                              test_minimal_config, env->share_dir);
    const bs_config_result *r = test_env_load_config(env, toml);
    CHECK(r->config != NULL);
    free(toml);
}

/* Radarr has `count` Movies "Movie 01".. (tmdb 1001..), each with the file
 * /movies/mNN.mkv, which is on the share. */
static void serve_movies(test_env *env, size_t count, const char *file_suffix)
{
    fake_movie *movies = bs_xcalloc(count, sizeof *movies);
    char **titles = bs_xcalloc(count, sizeof *titles);
    char **files = bs_xcalloc(count, sizeof *files);
    for (size_t i = 0; i < count; i++) {
        titles[i] = bs_xasprintf("Movie %02zu", i + 1);
        files[i] = bs_xasprintf("/movies/m%02zu%s.mkv", i + 1, file_suffix ? file_suffix : "");
        char *rel = bs_xasprintf("share/m%02zu%s.mkv", i + 1, file_suffix ? file_suffix : "");
        test_env_write(env, rel, "not really a video", 0644);
        free(rel);
        movies[i] = (fake_movie){.tmdb = 1001 + (long long)i, .title = titles[i], .year = 2000, .file = files[i],
                                 .date_added = "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&env->http, movies, count);
    for (size_t i = 0; i < count; i++) {
        free(titles[i]);
        free(files[i]);
    }
    free(titles);
    free(files);
    free(movies);
}

static bs_core *start(test_env *env, const char *extra_config)
{
    load_config(env, extra_config);
    serve_movies(env, 3, NULL);
    bs_core *core = test_env_start(env);
    bs_core_tick(core); /* the startup sync */
    return core;
}

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

static const char *focused_line(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(model(core));
    return item ? item->lines[0] : NULL;
}

static void event(bs_core *core, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number});
}

static void pause_event(bs_core *core, bool paused)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_PAUSE, .flag = paused});
}

static void end_file(bs_core *core, bs_player_end_reason reason, const char *error)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = reason, .text = error});
}

/* What mpv sends once a file is open: its duration, then the first frame. */
static void loaded(bs_core *core, double duration_s)
{
    if (duration_s > 0)
        event(core, BS_PLAYER_DURATION, duration_s);
    event(core, BS_PLAYER_LOADED, 1080);
}

/* Plays on to `s` seconds (time-pos and percent-pos, as mpv reports them). */
static void play_to(bs_core *core, double s, double duration_s)
{
    event(core, BS_PLAYER_TIME_POS, s);
    if (duration_s > 0)
        event(core, BS_PLAYER_PERCENT_POS, s * 100.0 / duration_s);
}

static void advance(test_env *env, int64_t ms)
{
    fake_clock_advance(&env->clock, ms);
    int64_t due = bs_core_next_deadline_ms(env->core);
    if (due >= 0 && env->clock.monotonic_ms >= due)
        bs_core_tick(env->core);
}

/* From the grid: open the `index`th Movie's page. */
static void open_page(bs_core *core, int index)
{
    for (int i = 0; i < index; i++)
        press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT);
}

/* Plays the `index`th Movie from its page's first button, to `s` seconds,
 * and stops with Back: what makes a Resume Point. */
static void watch_until(test_env *env, int index, double s, double duration_s)
{
    open_page(env->core, index);
    press(env->core, BS_ACTION_SELECT);
    loaded(env->core, duration_s);
    play_to(env->core, s, duration_s);
    press(env->core, BS_ACTION_BACK); /* "Stop watching?" */
    ANSWER_STOP(env->core);             /* Stop: back on the page */
    press(env->core, BS_ACTION_BACK); /* the grid */
}

/* ---- state.db ----------------------------------------------------------------- */

/* A watch_state column for `key`: NO_ROW without a row, -1 for NULL. */
static int64_t watch_column(test_env *env, const char *column, const char *key)
{
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL);
    free(path);
    char *sql = bs_xasprintf("SELECT %s FROM watch_state WHERE key = ?1", column);
    int64_t out = NO_ROW;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_type(st, 0) == SQLITE_NULL ? -1 : sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    free(sql);
    sqlite3_close(db);
    return out;
}

static int64_t resume_of(test_env *env, const char *key) { return watch_column(env, "resume_ms", key); }

/* ---- Starting ------------------------------------------------------------------- */

static void test_play_loads_the_path_mapped_file_paused_from_the_start(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 1);
    press(core, BS_ACTION_SELECT); /* Play */
    char *expected = bs_xasprintf("load %s/m02.mkv start=0 paused", env->share_dir);
    CHECK_INT(env->player.commands.count, 1);
    CHECK_STR(fake_player_last(&env->player, "load"), expected);
    free(expected);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(m->playback.phase, BS_PLAYBACK_STARTING);
    CHECK(m->playback.video);
    CHECK_STR(m->playback.subject.key, "tmdb:1002");
    CHECK_STR(m->playback.title, "Movie 02");
    CHECK(!m->overlay.active);
    CHECK(fake_artwork_has(&env->artwork, "paused yes")); /* images wait until it stops */
    CHECK_INT(watch_column(env, "watched", "tmdb:1002"), NO_ROW);
    test_env_free(env);
}

static void test_the_first_frame_unpauses_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(fake_player_count(&env->player, "pause"), 0); /* held until the first frame */
    loaded(core, 5400);
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause no");
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    CHECK_INT(model(core)->playback.duration_ms, 5400000);
    test_env_free(env);
}

static void test_mpv_overrides_from_the_config_go_with_the_load(void)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("%s[mpv]\nprofile = \"high-quality\"\nsub-font-size = \"60\"\n"
                              "[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n",
                              test_minimal_config, env->share_dir);
    test_env_load_config(env, toml);
    free(toml);
    serve_movies(env, 1, NULL);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_CONTAINS(fake_player_last(&env->player, "load"), " paused options=2");
    test_env_free(env);
}

/* Ticket 30: the read-ahead cache goes with every load, 500 MiB unless
 * [playback] cache_mb says otherwise (0: mpv's own, cache=auto). */
static void play_with_cache(const char *playback, int expected)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("%s%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config, playback,
                              env->share_dir);
    test_env_load_config(env, toml);
    free(toml);
    serve_movies(env, 1, NULL);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    CHECK_INT(env->player.cache_mb, expected);
    test_env_free(env);
}

static void test_the_cache_size_from_the_config_goes_with_the_load(void)
{
    play_with_cache("", 500);
    play_with_cache("[playback]\ncache_mb = 1024\n", 1024);
    play_with_cache("[playback]\ncache_mb = 0\n", 0);
}

/* 06 dropped its direct catalog.db check of the file path: Play covers it,
 * including after Radarr upgraded the file. */
static void test_after_an_upgrade_play_loads_the_new_file(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    char *old_path = bs_xasprintf("load %s/m01.mkv start=0 paused", env->share_dir);
    CHECK_STR(fake_player_last(&env->player, "load"), old_path);
    free(old_path);
    press(core, BS_ACTION_BACK);

    serve_movies(env, 3, "-2160p"); /* Radarr upgraded every file */
    core = test_env_start(env);
    bs_core_tick(core);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    char *new_path = bs_xasprintf("load %s/m01-2160p.mkv start=0 paused", env->share_dir);
    CHECK_STR(fake_player_last(&env->player, "load"), new_path);
    free(new_path);
    test_env_free(env);
}

/* ---- Start failures ------------------------------------------------------------ */

static void test_a_file_no_rule_maps_is_a_message_and_back_returns_to_the_page(void)
{
    test_env *env = test_env_new();
    load_config(env, NULL);
    fake_radarr_serve_movies(&env->http,
                             (fake_movie[]){{.tmdb = 1001, .title = "Elsewhere", .file = "/films/e.mkv",
                                             .date_added = "2026-01-01T00:00:00Z"}},
                             1);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(fake_player_count(&env->player, "load"), 0);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(m->playback.phase, BS_PLAYBACK_MESSAGE);
    CHECK(!m->playback.video);
    CHECK_CONTAINS(m->playback.message, "path_map");
    CHECK_CONTAINS(m->playback.message, "/films/e.mkv");
    CHECK(!fake_artwork_has(&env->artwork, "paused yes"));
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(focused_line(core), "Play");
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    test_env_free(env);
}

static void test_a_file_missing_from_the_share_is_a_message(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    char *file = bs_path_join(BS_PATH_POSIX, env->share_dir, "m01.mkv");
    fake_fs_fail(&env->fs, file, ENOENT);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(fake_player_count(&env->player, "load"), 0);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(model(core)->playback.message, "This file isn't on the Media Share. Check the path mapping or Radarr.");
    CHECK_STR(model(core)->playback.detail, file); /* plus the path */
    free(file);
    press(core, BS_ACTION_SELECT); /* OK also returns */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

static void test_an_unreadable_file_is_a_message(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    char *file = bs_path_join(BS_PATH_POSIX, env->share_dir, "m01.mkv");
    fake_fs_fail(&env->fs, file, EACCES);
    free(file);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(model(core)->playback.message,
              "bigscreen isn't allowed to read this file. Check its permissions on the NAS.");
    test_env_free(env);
}

/* The Player can't play it (mpv's end-file error before the first frame):
 * the Resume Point from an earlier session stays exactly as it was. */
static void test_a_player_failure_at_the_start_leaves_watch_state_untouched(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    watch_until(env, 0, 600, 5400);
    int64_t last_played = watch_column(env, "last_played_ms", "tmdb:1001");
    CHECK_INT(resume_of(env, "tmdb:1001"), 600000);
    fake_clock_advance(&env->clock, HOUR_MS);

    size_t pauses = fake_player_count(&env->player, "pause");
    open_page(core, 0);
    press(core, BS_ACTION_SELECT); /* Resume */
    event(core, BS_PLAYER_TIME_POS, 595);
    end_file(core, BS_PLAYER_END_ERROR, "unrecognized file format");
    const bs_screen_model *m = model(core);
    CHECK_INT(m->playback.phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(m->playback.message, "This doesn't look like a video file.");
    CHECK_INT(fake_player_count(&env->player, "pause"), pauses); /* never unpaused */
    CHECK_STR(env->artwork.calls.count ? env->artwork.calls.items[env->artwork.calls.count - 1] : NULL,
              "paused no");
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(focused_line(core), "Resume from 10:00");
    CHECK_INT(resume_of(env, "tmdb:1001"), 600000);
    CHECK_INT(watch_column(env, "last_played_ms", "tmdb:1001"), last_played);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
    test_env_free(env);
}

static void test_a_refused_load_is_a_message(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    env->player.load_result = -1;
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_MESSAGE);
    CHECK_CONTAINS(model(core)->playback.message, "video player");
    press(core, BS_ACTION_BACK);
    CHECK_INT(fake_player_count(&env->player, "stop"), 0);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    test_env_free(env);
}

/* ---- Resume and Play from start --------------------------------------------- */

/* Log lines, for the tests that check what the log says. */
static char log_buf[4096];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self, (void)level, (void)module;
    size_t n = strlen(log_buf);
    snprintf(log_buf + n, sizeof log_buf - n, "%s\n", message);
}

/* The log line gives the Resume Point too (ticket 51). */
static void test_resume_starts_5_s_before_the_resume_point(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    watch_until(env, 0, 600, 5400);
    open_page(core, 0);
    CHECK_STR(focused_line(core), "Resume from 10:00");
    log_buf[0] = '\0';
    bs_log_set_sink(capture, NULL);
    press(core, BS_ACTION_SELECT);
    bs_log_set_sink(NULL, NULL);
    char *expected = bs_xasprintf("load %s/m01.mkv start=595 paused", env->share_dir);
    CHECK_STR(fake_player_last(&env->player, "load"), expected);
    free(expected);
    CHECK_CONTAINS(log_buf, "play tmdb:1001 from 595000 ms (Resume Point 600000 ms, 5 s back): ");
    test_env_free(env);
}

static void test_play_from_start_ignores_the_resume_point(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    watch_until(env, 0, 600, 5400);
    open_page(core, 0);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Play from start");
    press(core, BS_ACTION_SELECT);
    CHECK_CONTAINS(fake_player_last(&env->player, "load"), "/m01.mkv start=0 paused");
    test_env_free(env);
}

static void test_play_from_start_in_the_menu_also_starts_at_0(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    watch_until(env, 0, 600, 5400);
    press(core, BS_ACTION_MENU); /* on the poster */
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    int from_start = -1;
    for (size_t i = 0; entries && i < entries->item_count; i++)
        if (strcmp(entries->items[i].lines[0], "Play from start") == 0)
            from_start = (int)i;
    CHECK(from_start >= 0);
    for (int i = 0; i < from_start; i++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_CONTAINS(fake_player_last(&env->player, "load"), "/m01.mkv start=0 paused");
    test_env_free(env);
}

static void test_a_resume_point_under_5_s_resumes_from_0(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    /* 5% of a 60 s clip is 3 s, so 4 s is kept. */
    watch_until(env, 0, 4, 60);
    CHECK_INT(resume_of(env, "tmdb:1001"), 4000);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_CONTAINS(fake_player_last(&env->player, "load"), "/m01.mkv start=0 paused");
    test_env_free(env);
}

/* ---- Saving the Resume Point ------------------------------------------------- */

static void test_the_resume_point_is_saved_about_every_10_s_while_playing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms + 10000);
    play_to(core, 300, 5400);
    advance(env, 9999);
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), NO_ROW);
    advance(env, 1);
    CHECK_INT(resume_of(env, "tmdb:1001"), 300000);
    CHECK_INT(watch_column(env, "duration_ms", "tmdb:1001"), 5400000);
    CHECK_INT(watch_column(env, "last_played_ms", "tmdb:1001"), env->clock.wall_ms);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
    play_to(core, 310.4, 5400);
    advance(env, 10000);
    CHECK_INT(resume_of(env, "tmdb:1001"), 310400);
    CHECK_INT(top_kind(core), BS_SCREEN_playback); /* saving doesn't stop anything */
    test_env_free(env);
}

static void test_pause_saves_and_holds_the_saves_until_resumed(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 400, 5400);
    press(core, BS_ACTION_SELECT); /* OK pauses */
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause yes");
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PAUSED);
    CHECK_INT(resume_of(env, "tmdb:1001"), 400000);
    pause_event(core, true); /* mpv confirms */
    /* No save is due while paused (the overlay's own timers still run, ticket 12). */
    CHECK(bs_core_next_deadline_ms(core) != env->clock.monotonic_ms + 10000);
    int64_t saved_at = watch_column(env, "last_played_ms", "tmdb:1001");
    advance(env, 60000);
    CHECK_INT(watch_column(env, "last_played_ms", "tmdb:1001"), saved_at);
    press(core, BS_ACTION_PLAY_PAUSE); /* and resumes */
    CHECK_STR(fake_player_last(&env->player, "pause"), "pause no");
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms + 10000);
    test_env_free(env);
}

/* Back asks "Stop watching?" (ticket 68); Stop there stops at once. */
static void test_back_and_stop_saves_and_returns_to_the_starting_button(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    watch_until(env, 0, 600, 5400);
    open_page(core, 0);
    press(core, BS_ACTION_RIGHT); /* Play from start */
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 900, 5400);
    fake_artwork_reset(&env->artwork);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_player_last(&env->player, ""), "stop");
    CHECK(fake_artwork_has(&env->artwork, "paused no"));
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(focused_line(core), "Play from start");
    CHECK_INT(resume_of(env, "tmdb:1001"), 900000);
    /* The page shows the new Resume Point at once. */
    const bs_model_section *b = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK_STR(b->items[0].lines[0], "Resume from 15:00");
    /* Events for the stopped file change nothing. */
    play_to(core, 950, 5400);
    end_file(core, BS_PLAYER_END_STOP, NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(resume_of(env, "tmdb:1001"), 900000);
    test_env_free(env);
}

static void test_play_returns_focus_to_play_which_now_reads_resume(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 2);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 125, 5400);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(focused_line(core), "Resume from 2:05");
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(bs_model_focused(model(core))->progress > 0); /* the poster's bar */
    test_env_free(env);
}

static void test_the_stop_action_and_closing_also_save(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 200, 5400);
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(resume_of(env, "tmdb:1001"), 200000);

    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 250, 5400);
    test_env_stop(env); /* bigscreen closing mid-film */
    CHECK_INT(resume_of(env, "tmdb:1001"), 250000);
    CHECK_STR(fake_player_last(&env->player, ""), "stop");
    test_env_free(env);
}

static void test_back_while_starting_stops_without_saving(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    event(core, BS_PLAYER_TIME_POS, 0);
    press(core, BS_ACTION_SELECT); /* OK does nothing until the first frame */
    CHECK_INT(fake_player_count(&env->player, "pause"), 0);
    press(core, BS_ACTION_BACK);
    CHECK_STR(fake_player_last(&env->player, ""), "stop");
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    test_env_free(env);
}

/* The minimum is the smaller of 2 min or 5% of the runtime. */
static void test_a_resume_point_needs_5_percent_of_a_short_runtime(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    watch_until(env, 0, 49, 1000); /* 5% = 50 s */
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    CHECK_INT(watch_column(env, "duration_ms", "tmdb:1001"), 1000000);
    watch_until(env, 0, 50, 1000);
    CHECK_INT(resume_of(env, "tmdb:1001"), 50000);
    (void)core;
    test_env_free(env);
}

static void test_a_resume_point_needs_2_minutes_of_a_long_runtime(void)
{
    test_env *env = test_env_new();
    start(env, NULL);
    watch_until(env, 0, 119, 7200); /* 5% = 6 min, so 2 min it is */
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    watch_until(env, 1, 120, 7200);
    CHECK_INT(resume_of(env, "tmdb:1002"), 2 * MIN_MS);
    test_env_free(env);
}

static void test_without_a_duration_the_minimum_is_2_minutes(void)
{
    test_env *env = test_env_new();
    start(env, NULL);
    watch_until(env, 0, 100, 0);
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    watch_until(env, 1, 130, 0);
    CHECK_INT(resume_of(env, "tmdb:1002"), 130000);
    test_env_free(env);
}

static void test_stopping_near_the_start_clears_an_earlier_resume_point(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    watch_until(env, 0, 1800, 5400);
    CHECK_INT(resume_of(env, "tmdb:1001"), 1800000);
    open_page(core, 0);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT); /* Play from start */
    loaded(core, 5400);
    play_to(core, 30, 5400);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    CHECK_STR(focused_line(core), "Play"); /* Play from start went with it */
    test_env_free(env);
}

/* ---- Watched ------------------------------------------------------------------- */

static void test_passing_90_percent_marks_it_watched_and_stop_saves_no_resume_point(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 1000);
    play_to(core, 899, 1000);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    play_to(core, 900, 1000);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    CHECK_INT(watch_column(env, "watched_at_ms", "tmdb:1001"), env->clock.wall_ms);
    advance(env, 10000); /* the periodic save keeps it cleared */
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    play_to(core, 950, 1000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    const bs_model_section *b = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK_STR(b->items[0].lines[0], "Play");
    CHECK_STR(b->items[b->item_count - 1].lines[0], "Mark unwatched");
    test_env_free(env);
}

static void test_percent_pos_alone_reaches_the_threshold(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 0); /* no duration reported */
    event(core, BS_PLAYER_TIME_POS, 3000);
    event(core, BS_PLAYER_PERCENT_POS, 89.9);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    event(core, BS_PLAYER_PERCENT_POS, 90.0);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    test_env_free(env);
}

static void test_the_threshold_comes_from_the_config(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "watched_threshold = 80\n");
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 1000);
    event(core, BS_PLAYER_TIME_POS, 799); /* time-pos and duration alone */
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    event(core, BS_PLAYER_TIME_POS, 800);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    test_env_free(env);
}

/* The end of the file marks it Watched by itself (PB-6): a 60 s clip ends
 * 8 s after its last time-pos, short of 90% and not early. */
static void test_the_end_of_the_file_returns_to_the_page_watched(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 1);
    press(core, BS_ACTION_SELECT);
    loaded(core, 60);
    play_to(core, 52, 60);
    CHECK_INT(watch_column(env, "watched", "tmdb:1002"), NO_ROW); /* 87%: not by the threshold */
    end_file(core, BS_PLAYER_END_EOF, NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(watch_column(env, "watched", "tmdb:1002"), 1);
    CHECK_INT(resume_of(env, "tmdb:1002"), -1);
    CHECK_INT(fake_player_count(&env->player, "stop"), 0); /* it had already stopped */
    CHECK(fake_artwork_has(&env->artwork, "paused no"));
    CHECK_STR(focused_line(core), "Play");
    press(core, BS_ACTION_BACK);
    CHECK(bs_model_focused(model(core))->watched); /* the tick on the poster */
    test_env_free(env);
}

/* PB-6: the last time-pos is a few ms short of the duration, so a 100%
 * threshold is never passed; the end of the file marks it all the same. */
static void test_the_end_of_the_file_marks_it_watched_at_a_100_percent_threshold(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "watched_threshold = 100\n");
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 2700);
    play_to(core, 2699.96, 2700);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    end_file(core, BS_PLAYER_END_EOF, NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    test_env_free(env);
}

/* PB-6: mpv reported neither a duration nor percent-pos: the end of the
 * file is still the end. */
static void test_the_end_of_a_file_with_no_duration_marks_it_watched(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 0);
    play_to(core, 3000, 0);
    end_file(core, BS_PLAYER_END_EOF, NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    CHECK_INT(resume_of(env, "tmdb:1001"), -1);
    test_env_free(env);
}

/* PB-3: an end of file 10 min into 90 with nothing logged (a read mpv
 * turned into an EOF, a truncated file, a wrong duration header) is not
 * the end: the Resume Point stays, nothing is marked, no message. */
static void test_an_early_end_of_file_keeps_the_resume_point_and_is_not_watched(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 600, 5400);
    end_file(core, BS_PLAYER_END_EOF, NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_OFF);
    CHECK_INT(resume_of(env, "tmdb:1001"), 600000);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
    CHECK_STR(focused_line(core), "Resume from 10:00");
    test_env_free(env);
}

/* PB-5: a scrub overshoots to 95% (Watched, the Resume Point cleared) and
 * comes straight back; watching on to 50% and stopping keeps 50% as the
 * Resume Point. Watched stays. */
static void test_a_seek_past_the_threshold_and_back_saves_the_resume_point_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 1620, 5400); /* 30% */
    play_to(core, 5130, 5400); /* 95% */
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    advance(env, 10000);
    CHECK_INT(resume_of(env, "tmdb:1001"), -1); /* past the threshold: none */
    play_to(core, 1630, 5400);
    play_to(core, 2700, 5400); /* 50% */
    advance(env, 10000);
    CHECK_INT(resume_of(env, "tmdb:1001"), 2700000); /* the periodic save */
    play_to(core, 2710, 5400);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, "tmdb:1001"), 2710000);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    CHECK_STR(focused_line(core), "Resume from 45:10");
    test_env_free(env);
}

/* PB-20: absurd or infinite seconds from the Player are clamped (10^9 s),
 * never cast out of range. */
static void test_absurd_times_from_the_player_are_clamped(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    bs_player_chapter list[] = {{0, "Start"}, {1e300, "Far"}};
    bs_core_on_player_event(core,
                            &(bs_player_event){.kind = BS_PLAYER_CHAPTER_LIST, .chapters = list, .chapter_count = 2});
    loaded(core, INFINITY);
    CHECK_INT(model(core)->playback.duration_ms, 1000000000000LL);
    event(core, BS_PLAYER_TIME_POS, 1e300);
    CHECK_INT(model(core)->playback.position_ms, 1000000000000LL);
    CHECK_INT(model(core)->playback.chapter_count, 2);
    if (model(core)->playback.chapter_count == 2)
        CHECK_INT(model(core)->playback.chapter_ms[1], 1000000000000LL);
    event(core, BS_PLAYER_TIME_POS, NAN);
    CHECK_INT(model(core)->playback.position_ms, 0);
    test_env_free(env);
}

/* The log says why a film's playback ended: "ended" only when it played
 * to its end, else who closed it. */
static void test_the_log_tells_a_stop_from_the_end_of_the_file(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 200, 5400);
    press(core, BS_ACTION_STOP);
    ANSWER_STOP(core);
    CHECK_CONTAINS(log_buf, "stopped by the user: tmdb:1001 closed");
    CHECK(!strstr(log_buf, "tmdb:1001 ended"));

    log_buf[0] = 0;
    press(core, BS_ACTION_SELECT);
    loaded(core, 1000);
    play_to(core, 999.9, 1000);
    end_file(core, BS_PLAYER_END_EOF, NULL);
    bs_log_set_sink(NULL, NULL);
    CHECK_CONTAINS(log_buf, "end of file: tmdb:1001 ended");
    test_env_free(env);
}

/* Story 116: stopping partway on a failure keeps the last good position
 * and never marks it Watched. */
static void test_a_failure_mid_play_saves_the_last_good_position(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    play_to(core, 1234, 5400);
    end_file(core, BS_PLAYER_END_ERROR, "read error");
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_MESSAGE); /* "Playback stopped: ..." */
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(resume_of(env, "tmdb:1001"), 1234000);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
    test_env_free(env);
}

/* ---- Input ----------------------------------------------------------------------- */

static void test_playback_takes_every_action(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    const bs_action others[] = {BS_ACTION_LEFT, BS_ACTION_RIGHT, BS_ACTION_UP, BS_ACTION_DOWN, BS_ACTION_MENU,
                                BS_ACTION_HOME, BS_ACTION_SEARCH};
    for (size_t i = 0; i < sizeof others / sizeof others[0]; i++)
        press(core, others[i]);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK(!model(core)->overlay.active);
    CHECK(!model(core)->rail.focused);
    CHECK_INT(model(core)->screen_count, 3);
    test_env_free(env);
}

static void test_the_model_carries_the_position_in_whole_seconds(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 61.7);
    CHECK_INT(model(core)->playback.position_ms, 61000);
    uint64_t rev = model(core)->revision;
    event(core, BS_PLAYER_TIME_POS, 61.9);
    CHECK_INT(model(core)->revision, rev); /* nothing to redraw */
    test_env_free(env);
}

/* ---- Load ids (D-loop decision 5): an earlier file's events are dropped ---- */

static void event_for(bs_core *core, uint64_t load_id, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number, .load_id = load_id});
}

static void end_file_for(bs_core *core, uint64_t load_id, bs_player_end_reason reason)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = reason,
                                                      .load_id = load_id});
}

/* Plays Movie A (index 0) to 10 min, stops it, and starts Movie B (index 1)
 * to its first frame: A's id in *a, B's in *b. */
static void a_then_b(test_env *env, uint64_t *a, uint64_t *b)
{
    bs_core *core = env->core;
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    *a = env->player.last_load_id;
    event_for(core, *a, BS_PLAYER_DURATION, 5400);
    event_for(core, *a, BS_PLAYER_LOADED, 1080);
    event_for(core, *a, BS_PLAYER_TIME_POS, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    press(core, BS_ACTION_BACK); /* the grid */
    open_page(core, 1);
    press(core, BS_ACTION_SELECT);
    *b = env->player.last_load_id;
    event_for(core, *b, BS_PLAYER_DURATION, 5400);
    event_for(core, *b, BS_PLAYER_LOADED, 1080);
}

static void test_each_load_gets_a_new_id_that_is_never_0(void)
{
    test_env *env = test_env_new();
    start(env, NULL);
    uint64_t a = 0, b = 0;
    a_then_b(env, &a, &b);
    CHECK(a != 0);
    CHECK(b != 0);
    CHECK(a != b);
    test_env_free(env);
}

static void test_an_end_file_for_an_earlier_load_does_not_close_the_new_session(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    uint64_t a = 0, b = 0;
    a_then_b(env, &a, &b);
    event_for(core, b, BS_PLAYER_TIME_POS, 300);
    size_t stops = fake_player_count(&env->player, "stop");
    end_file_for(core, a, BS_PLAYER_END_STOP);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    CHECK_INT(resume_of(env, "tmdb:1002"), NO_ROW); /* nothing saved */
    CHECK_INT(fake_player_count(&env->player, "stop"), stops);
    end_file_for(core, a, BS_PLAYER_END_EOF);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(watch_column(env, "watched", "tmdb:1002"), NO_ROW);
    /* B's own end ends it (early: its Resume Point is kept). */
    end_file_for(core, b, BS_PLAYER_END_EOF);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(resume_of(env, "tmdb:1002"), 300000);
    test_env_free(env);
}

static void test_a_time_pos_for_an_earlier_load_is_dropped(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    uint64_t a = 0, b = 0;
    a_then_b(env, &a, &b);
    event_for(core, b, BS_PLAYER_TIME_POS, 600);
    event_for(core, a, BS_PLAYER_TIME_POS, 3000);
    CHECK_INT(model(core)->playback.position_ms, 600000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, "tmdb:1002"), 600000);
    test_env_free(env);
}

/* The test fakes and the bench's stand-in send 0: the current session's. */
static void test_an_event_with_no_load_id_is_the_current_sessions(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    open_page(core, 0);
    press(core, BS_ACTION_SELECT);
    CHECK(env->player.last_load_id != 0);
    loaded(core, 60); /* load_id 0 */
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    play_to(core, 30, 60);
    CHECK_INT(model(core)->playback.position_ms, 30000);
    end_file(core, BS_PLAYER_END_EOF, NULL);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_play_loads_the_path_mapped_file_paused_from_the_start);
    RUN(test_the_first_frame_unpauses_it);
    RUN(test_mpv_overrides_from_the_config_go_with_the_load);
    RUN(test_the_cache_size_from_the_config_goes_with_the_load);
    RUN(test_after_an_upgrade_play_loads_the_new_file);
    RUN(test_a_file_no_rule_maps_is_a_message_and_back_returns_to_the_page);
    RUN(test_a_file_missing_from_the_share_is_a_message);
    RUN(test_an_unreadable_file_is_a_message);
    RUN(test_a_player_failure_at_the_start_leaves_watch_state_untouched);
    RUN(test_a_refused_load_is_a_message);
    RUN(test_resume_starts_5_s_before_the_resume_point);
    RUN(test_play_from_start_ignores_the_resume_point);
    RUN(test_play_from_start_in_the_menu_also_starts_at_0);
    RUN(test_a_resume_point_under_5_s_resumes_from_0);
    RUN(test_the_resume_point_is_saved_about_every_10_s_while_playing);
    RUN(test_pause_saves_and_holds_the_saves_until_resumed);
    RUN(test_back_and_stop_saves_and_returns_to_the_starting_button);
    RUN(test_play_returns_focus_to_play_which_now_reads_resume);
    RUN(test_the_stop_action_and_closing_also_save);
    RUN(test_back_while_starting_stops_without_saving);
    RUN(test_a_resume_point_needs_5_percent_of_a_short_runtime);
    RUN(test_a_resume_point_needs_2_minutes_of_a_long_runtime);
    RUN(test_without_a_duration_the_minimum_is_2_minutes);
    RUN(test_stopping_near_the_start_clears_an_earlier_resume_point);
    RUN(test_passing_90_percent_marks_it_watched_and_stop_saves_no_resume_point);
    RUN(test_percent_pos_alone_reaches_the_threshold);
    RUN(test_the_threshold_comes_from_the_config);
    RUN(test_the_end_of_the_file_returns_to_the_page_watched);
    RUN(test_the_end_of_the_file_marks_it_watched_at_a_100_percent_threshold);
    RUN(test_the_end_of_a_file_with_no_duration_marks_it_watched);
    RUN(test_an_early_end_of_file_keeps_the_resume_point_and_is_not_watched);
    RUN(test_a_seek_past_the_threshold_and_back_saves_the_resume_point_again);
    RUN(test_absurd_times_from_the_player_are_clamped);
    RUN(test_the_log_tells_a_stop_from_the_end_of_the_file);
    RUN(test_a_failure_mid_play_saves_the_last_good_position);
    RUN(test_playback_takes_every_action);
    RUN(test_the_model_carries_the_position_in_whole_seconds);
    RUN(test_each_load_gets_a_new_id_that_is_never_0);
    RUN(test_an_end_file_for_an_earlier_load_does_not_close_the_new_session);
    RUN(test_a_time_pos_for_an_earlier_load_is_dropped);
    RUN(test_an_event_with_no_load_id_is_the_current_sessions);
    return test_report();
}
