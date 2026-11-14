/* Playback failures and Unplayable (ticket 21): the eight reasons at the
 * start (the asynchronous file check, the Player before its first frame)
 * and partway through; the Unplayable lifecycle (set, shown on posters,
 * cards, rows and pages, left out of Continue Watching and Recently Added,
 * cleared when Play works, reset by an upgraded file); the Media Share
 * Notice; the hung-share waits (5 s, 60 s) and Back always working.
 * Actions, fake fs answers, scripted Player events and Clock advances in;
 * the Screen Model, the Player's commands, Notices and state.db out. */
#include <errno.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/failure.h"
#include "core/library.h"
#include "core/log.h"
#include "harness.h"

#define NO_ROW (-2)
#define NOW 1794182400000LL
#define DAY (24LL * 60 * 60 * 1000)

#define DAMAGED "This file looks damaged."
#define SHARE_GONE_PREFIX "The Media Share isn't available at "

/* ---- Driving it ------------------------------------------------------------ */

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }
static const bs_model_playback *pb(bs_core *core) { return &model(core)->playback; }

static void event(bs_core *core, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number});
}

static void end_file(bs_core *core, bs_player_end_reason reason, const char *error, const char *detail)
{
    bs_core_on_player_event(
        core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = reason, .text = error, .detail = detail});
}

static void cache_reading(bs_core *core, bool reading)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_CACHE_STATE, .flag = !reading});
}

static void loaded(bs_core *core, double duration_s)
{
    event(core, BS_PLAYER_DURATION, duration_s);
    event(core, BS_PLAYER_LOADED, 1080);
}

static void advance(test_env *env, int64_t ms)
{
    int64_t end = env->clock.monotonic_ms + ms;
    for (int guard = 0; guard < 1000; guard++) {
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

/* /movies and /tv map to share/movies and share/tv. */
static char *movies_dir(test_env *env) { return bs_path_join(BS_PATH_POSIX, env->share_dir, "movies"); }

static void load_config(test_env *env)
{
    char *movies = movies_dir(env);
    char *tv = bs_path_join(BS_PATH_POSIX, env->share_dir, "tv");
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n",
                              test_minimal_config, movies, tv);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    free(movies);
    free(tv);
}

/* Radarr's Movies "Movie 01".. (tmdb 1001..), files /movies/mNN.mkv on the
 * share, added `added` with size `size`. */
static void serve_movies(test_env *env, size_t count, const char *added, long long size)
{
    fake_movie movies[8];
    char titles[8][32], files[8][48];
    for (int i = 0; i < (int)count && i < 8; i++) {
        snprintf(titles[i], sizeof titles[i], "Movie %02d", i + 1);
        snprintf(files[i], sizeof files[i], "/movies/m%02d.mkv", i + 1);
        char *rel = bs_xasprintf("share/movies/m%02d.mkv", i + 1);
        test_env_write(env, rel, "not really a video", 0644);
        free(rel);
        movies[i] = (fake_movie){.tmdb = 1001 + (long long)i, .title = titles[i], .year = 2000, .file = files[i],
                                 .date_added = added, .size = size};
    }
    fake_radarr_serve_movies(&env->http, movies, count);
}

static bs_core *start(test_env *env, size_t movies)
{
    load_config(env);
    serve_movies(env, movies, "2026-01-01T00:00:00Z", 1000);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    return core;
}

/* From the Movies grid: the `index`th Movie's page, then Play. */
static void play(bs_core *core, int index)
{
    for (int i = 0; i < index; i++)
        press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_SELECT);
}

static char *file_of(test_env *env, int n)
{
    char *dir = movies_dir(env);
    char *name = bs_xasprintf("m%02d.mkv", n);
    char *path = bs_path_join(BS_PATH_POSIX, dir, name);
    free(dir);
    free(name);
    return path;
}

static const bs_model_item *grid_item(bs_core *core, int index)
{
    const bs_model_section *g = bs_model_find_section(model(core), BS_SECTION_GRID);
    return g && (size_t)index < g->item_count ? &g->items[index] : NULL;
}

static const char *notice(bs_core *core, const char *key)
{
    const bs_model_notices *n = &model(core)->notices;
    for (size_t i = 0; i < n->count; i++)
        if (strcmp(n->items[i].key, key) == 0)
            return n->items[i].sentence;
    return NULL;
}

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

/* ---- The file check at the start -------------------------------------------------- */

/* An unmounted share that left its mount point as an empty folder: a file
 * in a Movie's folder there is "missing", but that's an outage, so it's
 * the Media Share message and Notice, never an Unplayable mark. */
static void test_an_empty_mount_point_is_the_share_being_unavailable_not_a_missing_file(void)
{
    test_env *env = test_env_new();
    load_config(env);
    fake_movie movies[] = {{.tmdb = 2001, .title = "Dune", .year = 2021, .file = "/movies/Dune (2021)/dune.mkv",
                            .date_added = "2026-01-01T00:00:00Z", .size = 1000}};
    fake_radarr_serve_movies(&env->http, movies, 1);
    char *dir = movies_dir(env);
    test_env_mkdir(env, "share/movies"); /* there, but empty */
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    fake_fs_share(&env->fs, dir);
    play(core, 0);
    char *expected = bs_xasprintf("The Media Share isn't available at %s.", dir);
    CHECK_STR(pb(core)->message, expected);
    CHECK(notice(core, "media-share") != NULL);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->info.unplayable == NULL); /* no mark */
    CHECK_INT(env->fs.share_sync_calls, 0); /* the share's state came with the answer */
    free(expected);
    free(dir);
    test_env_free(env);
}

static void test_each_file_check_reason_is_one_sentence_with_its_detail(void)
{
    static const struct {
        int err;
        const char *message;
        bool path_detail;
        const char *detail;
    } cases[] = {
        {ENOENT, "This file isn't on the Media Share. Check the path mapping or Radarr.", true, NULL},
        {EACCES, "bigscreen isn't allowed to read this file. Check its permissions on the NAS.", false,
         "Run bigscreen --check --files to list every file with this problem."},
        {EPERM, "bigscreen isn't allowed to read this file. Check its permissions on the NAS.", false,
         "Run bigscreen --check --files to list every file with this problem."},
        {EIO, "The Media Share couldn't read this file.", false, NULL},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        test_env *env = test_env_new();
        bs_core *core = start(env, 2);
        char *file = file_of(env, 1);
        char *dir = movies_dir(env);
        fake_fs_share(&env->fs, dir);
        free(dir);
        fake_fs_fail(&env->fs, file, cases[i].err);
        play(core, 0);
        CHECK_INT(fake_player_count(&env->player, "load"), 0);
        CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
        CHECK_STR(pb(core)->heading, "Couldn't play Movie 01");
        CHECK_STR(pb(core)->message, cases[i].message);
        if (cases[i].path_detail)
            CHECK_STR(pb(core)->detail, file);
        else if (cases[i].detail)
            CHECK_STR(pb(core)->detail, cases[i].detail);
        else
            CHECK(pb(core)->detail == NULL);
        CHECK(notice(core, "media-share") == NULL);
        press(core, BS_ACTION_SELECT); /* OK: back on the page, with the reason line */
        CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
        CHECK_STR(model(core)->info.unplayable, cases[i].message);
        CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
        CHECK_INT(env->fs.share_sync_calls, 0);
        free(file);
        test_env_free(env);
    }
}

static void test_an_unavailable_share_raises_the_notice_and_marks_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    char *dir = movies_dir(env);
    fake_fs_share(&env->fs, dir);
    fake_fs_fail(&env->fs, dir, ENOENT); /* not mounted: the root itself is gone */
    play(core, 0);
    char *sentence = bs_xasprintf(SHARE_GONE_PREFIX "%s.", dir);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(pb(core)->message, sentence);
    CHECK_STR(notice(core, "media-share"), sentence);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK(model(core)->info.unplayable == NULL);
    press(core, BS_ACTION_BACK);
    CHECK(!grid_item(core, 0)->unplayable);
    CHECK_INT(env->fs.share_sync_calls, 0);
    free(sentence);
    free(dir);
    test_env_free(env);
}

/* A file check that times out: the server can't be reached, so the share
 * is down and nothing more is asked of it, on the probe or the core. */
static void test_a_start_check_that_times_out_never_asks_the_share_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    char *dir = movies_dir(env);
    char *file = file_of(env, 1);
    fake_fs_share(&env->fs, dir);
    fake_fs_fail(&env->fs, file, ETIMEDOUT);
    play(core, 0);
    char *sentence = bs_xasprintf(SHARE_GONE_PREFIX "%s.", dir);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(pb(core)->message, sentence);
    CHECK_STR(notice(core, "media-share"), sentence);
    CHECK_INT(fake_player_count(&env->player, "load"), 0);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->info.unplayable == NULL); /* no mark */
    CHECK_INT(env->fs.classify_followups, 0);
    CHECK_INT(env->fs.share_sync_calls, 0);
    free(sentence);
    free(file);
    free(dir);
    test_env_free(env);
}

/* A Windows host (the fake fs in the windows style): Radarr's /movies is
 * D:\Movies. The message, its detail and the Notice show backslashes. */
static void test_on_windows_the_message_and_notice_show_backslashes(void)
{
    test_env *env = test_env_new();
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = 'D:\\Movies'\n", test_minimal_config);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    fake_movie movies[] = {{.tmdb = 1001, .title = "Movie 01", .year = 2000, .file = "/movies/m01.mkv",
                            .date_added = "2026-01-01T00:00:00Z", .size = 1000},
                           {.tmdb = 1002, .title = "Movie 02", .year = 2000, .file = "/movies/m02.mkv",
                            .date_added = "2026-01-01T00:00:00Z", .size = 1000}};
    test_env_write(env, "drives/D/Movies/m01.mkv", "not really a video", 0644);
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);

    /* m02 isn't there, but the share is: not found, with the file's path */
    play(core, 1);
    CHECK_STR(pb(core)->message, "This file isn't on the Media Share. Check the path mapping or Radarr.");
    CHECK_STR(pb(core)->detail, "D:\\Movies\\m02.mkv");
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_BACK);

    /* the share itself is gone */
    fake_fs_fail(&env->fs, "D:/Movies", ENOENT);
    play(core, 0);
    CHECK_STR(pb(core)->message, SHARE_GONE_PREFIX "D:\\Movies.");
    CHECK_STR(notice(core, "media-share"), SHARE_GONE_PREFIX "D:\\Movies.");
    test_env_free(env);
}

/* The play line in the log shows the file as the host shows paths. */
static char log_buf[4096];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self, (void)level, (void)module;
    size_t n = strlen(log_buf);
    snprintf(log_buf + n, sizeof log_buf - n, "%s\n", message);
}

static void test_on_windows_the_play_log_line_shows_backslashes(void)
{
    test_env *env = test_env_new();
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = '\\\\Vault\\Public\\Movies'\n",
                              test_minimal_config);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    fake_movie movies[] = {{.tmdb = 1001, .title = "Movie 01", .year = 2000, .file = "/movies/m01.mkv",
                            .date_added = "2026-01-01T00:00:00Z", .size = 1000}};
    test_env_write(env, "drives/UNC/Vault/Public/Movies/m01.mkv", "not really a video", 0644);
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    play(core, 0);
    bs_log_set_sink(NULL, NULL);
    CHECK_INT(fake_player_count(&env->player, "load"), 1);
    CHECK_CONTAINS(log_buf, "play tmdb:1001 from 0 ms: \\\\Vault\\Public\\Movies\\m01.mkv");
    CHECK(!strstr(log_buf, "//Vault"));
    test_env_free(env);
}

/* Windows couldn't sign in to the share's server: Play's start check raises
 * the same media-share sentence as the start-up check, hint and all, so the
 * Notice isn't raised twice in two wordings (batch 16 step 6). The message
 * on screen is unchanged. */
static void test_a_share_that_needs_a_sign_in_says_so_on_play(void)
{
    test_env *env = test_env_new();
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = '\\\\Vault\\Public\\Movies'\n",
                              test_minimal_config);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    fake_movie movies[] = {{.tmdb = 1001, .title = "Movie 01", .year = 2000, .file = "/movies/m01.mkv",
                            .date_added = "2026-01-01T00:00:00Z", .size = 1000}};
    test_env_write(env, "drives/UNC/Vault/Public/Movies/m01.mkv", "not really a video", 0644);
    fake_radarr_serve_movies(&env->http, movies, 1);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    fake_fs_fail(&env->fs, "//Vault/Public", BS_FS_ESIGNIN);
    play(core, 0);
    CHECK_STR(pb(core)->message, SHARE_GONE_PREFIX "\\\\Vault\\Public\\Movies.");
    CHECK_STR(notice(core, "media-share"), SHARE_GONE_PREFIX "\\\\Vault\\Public\\Movies. Check the credentials "
                                                             "Windows has saved for Vault (Credential Manager).");
    CHECK_INT(fake_player_count(&env->player, "load"), 0);
    test_env_free(env);
}

/* ---- The Player before its first frame -------------------------------------------- */

static void test_each_player_reason_at_the_start(void)
{
    static const struct {
        const char *error, *detail, *message, *shown_detail;
    } cases[] = {
        {"unrecognized file format", "Failed to recognize file format.", "This doesn't look like a video file.", NULL},
        {"no audio or video data played", "[vd] Failed to initialize a decoder for codec 'av1'.",
         "bigscreen can't play this file's video format (av1).", NULL},
        {"loading failed", "[ffmpeg/demuxer] matroska,webm: Invalid data found when processing input", DAMAGED, NULL},
        {"loading failed", NULL, "Couldn't play this file.", "loading failed"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        test_env *env = test_env_new();
        bs_core *core = start(env, 1);
        play(core, 0);
        CHECK_INT(fake_player_count(&env->player, "load"), 1);
        end_file(core, BS_PLAYER_END_ERROR, cases[i].error, cases[i].detail);
        CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
        CHECK_STR(pb(core)->message, cases[i].message);
        if (cases[i].shown_detail)
            CHECK_STR(pb(core)->detail, cases[i].shown_detail);
        press(core, BS_ACTION_BACK);
        if (strcmp(cases[i].message, "Couldn't play this file.") == 0)
            CHECK(model(core)->info.unplayable == NULL); /* Unknown: not a known reason, so no mark */
        else
            CHECK_STR(model(core)->info.unplayable, cases[i].message); /* the file's fault */
        test_env_free(env);
    }
}

/* ---- The Unplayable lifecycle ------------------------------------------------------- */

static void test_a_mark_shows_on_the_poster_and_page_and_play_clears_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    CHECK(!grid_item(core, 0)->unplayable);
    play(core, 0);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "Invalid data found when processing input");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(model(core)->info.unplayable, DAMAGED);
    CHECK_STR(bs_model_focused(model(core))->lines[0], "Play"); /* Play is never blocked */
    press(core, BS_ACTION_BACK);
    CHECK(grid_item(core, 0)->unplayable);
    CHECK(!grid_item(core, 1)->unplayable);

    /* The file was fixed (or replaced under the same name): Play works. */
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(fake_player_count(&env->player, "load"), 2);
    loaded(core, 5400);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK(model(core)->info.unplayable == NULL);
    press(core, BS_ACTION_BACK);
    CHECK(!grid_item(core, 0)->unplayable);
    test_env_free(env);
}

static void test_an_upgraded_file_starts_clean(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    end_file(core, BS_PLAYER_END_ERROR, "unrecognized file format", NULL);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_BACK);
    CHECK(grid_item(core, 0)->unplayable);

    /* The same mark survives a restart while the file is the same... */
    test_env_stop(env);
    core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(grid_item(core, 0)->unplayable);

    /* ...and an upgrade (same path, new size and dateAdded) starts clean. */
    serve_movies(env, 1, "2026-06-01T00:00:00Z", 2000);
    test_env_stop(env);
    core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(!grid_item(core, 0)->unplayable);
    test_env_free(env);
}

/* Home: Continue Watching and Recently Added Movies leave it out. */
static const bs_model_section *home_row(bs_core *core, const char *title)
{
    const bs_screen_model *m = model(core);
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].title && strcmp(m->sections[i].title, title) == 0)
            return &m->sections[i];
    return NULL;
}

static bool row_has(bs_core *core, const char *title, const char *key)
{
    const bs_model_section *s = home_row(core, title);
    for (size_t i = 0; s && i < s->item_count; i++)
        if (s->items[i].subject.key && strcmp(s->items[i].subject.key, key) == 0)
            return true;
    return false;
}

static void test_unplayable_movies_leave_continue_watching_and_recently_added(void)
{
    test_env *env = test_env_new();
    load_config(env);
    char added[32];
    snprintf(added, sizeof added, "2026-11-0%dT00:00:00Z", 5); /* 4 days before the fake Clock */
    serve_movies(env, 3, added, 1000);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(row_has(core, "Recently Added Movies", "tmdb:1002"));

    /* Movie 01 gets a Resume Point. */
    test_open_section(core, BS_RAIL_MOVIES);
    play(core, 0);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    press(core, BS_ACTION_BACK);
    /* Movie 02 fails. */
    play(core, 1);
    end_file(core, BS_PLAYER_END_ERROR, "unrecognized file format", NULL);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_BACK);
    test_open_section(core, BS_RAIL_HOME);
    CHECK(row_has(core, "Continue Watching", "tmdb:1001"));
    CHECK(!row_has(core, "Recently Added Movies", "tmdb:1002"));
    CHECK(row_has(core, "Recently Added Movies", "tmdb:1003"));

    /* Movie 01 resumes from Continue Watching and turns out damaged. */
    const bs_model_section *cw = home_row(core, "Continue Watching");
    CHECK(cw && cw->item_count == 1 && !cw->items[0].unplayable);
    for (int i = 0; i < 4; i++)
        press(core, BS_ACTION_UP); /* the top row */
    press(core, BS_ACTION_SELECT); /* resumes at once */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "EBML header parsing failed");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(!row_has(core, "Continue Watching", "tmdb:1001"));
    CHECK(!row_has(core, "Recently Added Movies", "tmdb:1001")); /* not offered there instead */
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), 600000); /* its Resume Point is kept */
    test_env_free(env);
}

/* Batch 12 steps 3 and 4: a mark is BS_CHANGE_UNPLAYABLE. Home's rules read
 * the marks; the grid and the Movie page read them in build_model, so they
 * are not reloaded for it. Home is parked, so it only goes stale: it
 * reloads when its section is opened, and then leaves the Movie out. */
static void test_setting_a_mark_reloads_home_and_not_the_grids(void)
{
    test_env *env = test_env_new();
    load_config(env);
    serve_movies(env, 2, "2026-11-05T00:00:00Z", 1000); /* 4 days before the fake Clock */
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(row_has(core, "Recently Added Movies", "tmdb:1001"));
    test_open_section(core, BS_RAIL_MOVIES); /* the Movies grid, Home parked */
    play(core, 0);
    uint64_t reloads = bs_core_reload_count(core);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "Invalid data found when processing input");
    CHECK_INT(bs_core_reload_count(core) - reloads, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(model(core)->info.unplayable, DAMAGED);
    press(core, BS_ACTION_BACK);
    CHECK(grid_item(core, 0)->unplayable);
    CHECK_INT(bs_core_reload_count(core) - reloads, 0);
    test_open_section(core, BS_RAIL_HOME);
    CHECK_INT(bs_core_reload_count(core) - reloads, 1); /* Home, as it is shown */
    CHECK(!row_has(core, "Recently Added Movies", "tmdb:1001"));
    CHECK(row_has(core, "Recently Added Movies", "tmdb:1002"));
    test_env_free(env);
}

/* Episodes: the row's mark, the page's reason line, and Next Up keeping
 * its card with the mark. */
static void test_an_unplayable_episode_keeps_its_next_up_card_with_the_mark(void)
{
    test_env *env = test_env_new();
    load_config(env);
    fake_episode eps[3];
    for (int i = 0; i < 3; i++) {
        char *rel = bs_xasprintf("share/tv/Show/S01E%02d.mkv", i + 1);
        test_env_write(env, rel, "not really a video", 0644);
        free(rel);
        eps[i] = (fake_episode){1, i + 1, 9000 + i + 1, NULL, "2025-01-01T02:00:00Z", 500 + i + 1, NULL, 45};
    }
    fake_series series[] = {{.tvdb = 90, .title = "Show", .year = 2025, .episodes = eps, .episode_count = 3}};
    fake_sonarr_serve(&env->http, series, 1);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);

    /* Watch S1·E1 from the Series page: Next Up is S1·E2. */
    test_open_section(core, BS_RAIL_SERIES);
    press(core, BS_ACTION_SELECT); /* the Series page */
    press(core, BS_ACTION_SELECT); /* Play S1·E1 */
    loaded(core, 2700);
    event(core, BS_PLAYER_TIME_POS, 2690);
    event(core, BS_PLAYER_PERCENT_POS, 99.6);
    press(core, BS_ACTION_STOP); /* (Back would dismiss the Next Episode prompt) */
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    press(core, BS_ACTION_BACK);
    test_open_section(core, BS_RAIL_HOME);
    const bs_model_section *next = home_row(core, "Next Up");
    CHECK(next && next->item_count == 1 && !next->items[0].unplayable);
    for (int i = 0; i < 4; i++)
        press(core, BS_ACTION_UP);
    press(core, BS_ACTION_SELECT); /* plays S1·E2 at once */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "[mkv] Invalid data");
    CHECK_STR(pb(core)->message, DAMAGED);
    press(core, BS_ACTION_SELECT);
    next = home_row(core, "Next Up");
    CHECK(next && next->item_count == 1);
    CHECK(next && next->items[0].unplayable); /* still offered, with the mark */

    /* The Series page: the row's mark and the reason line for Play S1·E2. */
    test_open_section(core, BS_RAIL_SERIES);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(model(core)->info.unplayable, DAMAGED);
    const bs_model_section *list = bs_model_find_section(model(core), BS_SECTION_EPISODE_LIST);
    CHECK(list && list->item_count == 3);
    CHECK(list && !list->items[0].unplayable && list->items[1].unplayable && !list->items[2].unplayable);

    /* Auto-play from S1·E1 into it stops on "S1·E2 can't be played"
     * (ticket 14's end screen) instead of trying it. */
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN); /* the Episode list */
    for (int i = 0; i < 3 && strcmp(bs_model_focused(model(core))->subject.key, "tvdb:90:ep:9001") != 0; i++)
        press(core, BS_ACTION_UP); /* S1·E1 */
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    loaded(core, 2700);
    event(core, BS_PLAYER_TIME_POS, 2699);
    size_t loads = fake_player_count(&env->player, "load");
    end_file(core, BS_PLAYER_END_EOF, NULL, NULL);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_END);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_UNPLAYABLE);
    CHECK_STR(pb(core)->end_title, "S1·E2 can't be played");
    CHECK_INT(fake_player_count(&env->player, "load"), loads);
    test_env_free(env);
}

/* ---- Marks name their file (D-stalls step 5) ------------------------------------------ */

/* How many Unplayable marks catalog.db holds, through a connection of its own. */
static int mark_count(test_env *env)
{
    char *path = bs_dirs_catalog_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL);
    free(path);
    int out = -1;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT count(*) FROM unplayable", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

/* A sync of both sources now (Refresh catalog), against what the fakes serve. */
static void sync_now(bs_core *core)
{
    bs_core_refresh_catalog(core);
    for (int i = 0; i < 4; i++)
        bs_core_tick(core);
}

/* On the Movies grid: focus the `index`th poster, from wherever focus is in the grid. */
static void focus_poster(bs_core *core, int index)
{
    for (int guard = 0; guard < 16; guard++) {
        const bs_model_item *focused = bs_model_focused(model(core));
        const bs_model_item *want = grid_item(core, index);
        if (!focused || !want || strcmp(focused->subject.key, want->subject.key) == 0)
            return;
        const bs_model_section *g = bs_model_find_section(model(core), BS_SECTION_GRID);
        int at = 0;
        while (g && at < (int)g->item_count && strcmp(g->items[at].subject.key, focused->subject.key) != 0)
            at++;
        press(core, at < index ? BS_ACTION_RIGHT : BS_ACTION_LEFT);
    }
}

/* From the Movies grid: Play the `index`th Movie and fail it as damaged,
 * back on the grid. */
static void fail_movie(bs_core *core, int index)
{
    focus_poster(core, index);
    play(core, 0);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "Invalid data found when processing input");
    press(core, BS_ACTION_SELECT); /* the message: back to the page */
    press(core, BS_ACTION_BACK);   /* the grid */
}

/* The Menu on the focused item, then its entry `label`. */
static bool menu_pick(bs_core *core, const char *label)
{
    press(core, BS_ACTION_MENU);
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    for (size_t i = 0; entries && i < entries->item_count; i++) {
        if (strcmp(entries->items[i].lines[0], label) == 0) {
            for (size_t k = 0; k < i; k++)
                press(core, BS_ACTION_DOWN);
            press(core, BS_ACTION_SELECT);
            return true;
        }
    }
    press(core, BS_ACTION_BACK);
    return false;
}

static void test_a_mark_whose_file_was_replaced_is_deleted_by_the_next_sync(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    fail_movie(core, 0);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(grid_item(core, 0)->unplayable);
    CHECK_INT(mark_count(env), 1);

    /* Radarr now has another file for it (new size and dateAdded). */
    serve_movies(env, 2, "2026-06-01T00:00:00Z", 2000);
    sync_now(core);
    CHECK(!grid_item(core, 0)->unplayable);
    CHECK_INT(mark_count(env), 0);
    test_env_free(env);
}

static void test_a_mark_whose_title_left_the_catalog_is_deleted_by_the_next_sync(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    fail_movie(core, 1);
    CHECK(grid_item(core, 1)->unplayable);
    CHECK_INT(mark_count(env), 1);

    serve_movies(env, 1, "2026-01-01T00:00:00Z", 1000); /* Movie 02 is gone from Radarr */
    sync_now(core);
    CHECK(grid_item(core, 1) == NULL);
    CHECK(!grid_item(core, 0)->unplayable);
    CHECK_INT(mark_count(env), 0);
    test_env_free(env);
}

/* "Show": S1·E1 and S1·E2 are one file, S1·E3 its own. */
static const fake_episode two_part_eps[] = {
    {1, 1, 9001, NULL, "2025-01-01T02:00:00Z", 501, NULL, 45},
    {1, 2, 9002, NULL, "2025-01-01T02:00:00Z", 501, NULL, 45},
    {1, 3, 9003, NULL, "2025-01-08T02:00:00Z", 503, NULL, 45},
};

static const char *const two_part_paths[] = {"/tv/Show/S01E01-E02.mkv", "/tv/Show/S01E01-E02.mkv",
                                             "/tv/Show/S01E03.mkv"};

static bs_core *start_with_show(test_env *env, fake_series *series)
{
    load_config(env);
    test_env_write(env, "share/tv/Show/S01E01-E02.mkv", "not really a video", 0644);
    test_env_write(env, "share/tv/Show/S01E03.mkv", "not really a video", 0644);
    *series = (fake_series){.tvdb = 90, .title = "Show", .year = 2025, .episodes = two_part_eps, .episode_count = 3,
                            .file_paths = two_part_paths};
    fake_sonarr_serve(&env->http, series, 1);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* From the Series page of "Show": Play S1·E1 (its main button) and fail it. */
static void fail_first_episode(bs_core *core)
{
    test_open_section(core, BS_RAIL_SERIES);
    press(core, BS_ACTION_SELECT); /* the Series page */
    press(core, BS_ACTION_SELECT); /* Play S1·E1 */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "[mkv] Invalid data");
    CHECK_STR(pb(core)->message, DAMAGED);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
}

static bool row_unplayable(bs_core *core, size_t row)
{
    const bs_model_section *list = bs_model_find_section(model(core), BS_SECTION_EPISODE_LIST);
    return list && row < list->item_count && list->items[row].unplayable;
}

static bool episode_unplayable(bs_core *core, const char *key)
{
    return bs_library_unplayable(bs_core_library_db(core), BS_SUBJECT_EPISODE, key, NULL);
}

static void test_a_mark_on_a_multi_episode_file_shows_on_every_episode_of_it(void)
{
    test_env *env = test_env_new();
    fake_series series;
    bs_core *core = start_with_show(env, &series);
    fail_first_episode(core);
    /* The page lists the file once ("S1·E1–E2"), with the mark. */
    const bs_model_section *list = bs_model_find_section(model(core), BS_SECTION_EPISODE_LIST);
    CHECK(list && list->item_count == 2);
    CHECK(row_unplayable(core, 0) && !row_unplayable(core, 1));
    /* Every Episode on the file is Unplayable (Home's cards, Auto-play). */
    CHECK(episode_unplayable(core, "tvdb:90:ep:9001"));
    CHECK(episode_unplayable(core, "tvdb:90:ep:9002"));
    CHECK(!episode_unplayable(core, "tvdb:90:ep:9003"));
    CHECK_INT(mark_count(env), 1); /* one mark, for the one file */
    test_env_free(env);
}

/* A sync that moves Episodes on or off a marked multi-episode file, with
 * the file itself unchanged (so the prune deletes nothing), changes which
 * Episodes are Unplayable at once (Codex R2D1, ticket 200). */
static void test_an_episode_leaving_or_joining_a_marked_file_follows_it_at_the_next_sync(void)
{
    test_env *env = test_env_new();
    fake_series series;
    bs_core *core = start_with_show(env, &series);
    fail_first_episode(core);
    CHECK(episode_unplayable(core, "tvdb:90:ep:9001") && episode_unplayable(core, "tvdb:90:ep:9002"));

    /* S1·E2 is re-imported as its own file 601; 501 stays as it was for S1·E1. */
    static const char *const split_paths[] = {"/tv/Show/S01E01-E02.mkv", "/tv/Show/S01E02.mkv",
                                              "/tv/Show/S01E03.mkv"};
    fake_episode split[3];
    memcpy(split, two_part_eps, sizeof split);
    split[1].file = 601;
    series.episodes = split;
    series.file_paths = split_paths;
    series.stats = "split";
    fake_sonarr_serve(&env->http, &series, 1);
    sync_now(core);
    CHECK_INT(mark_count(env), 1);
    CHECK(episode_unplayable(core, "tvdb:90:ep:9001"));
    CHECK(!episode_unplayable(core, "tvdb:90:ep:9002"));
    CHECK(!episode_unplayable(core, "tvdb:90:ep:9003"));

    /* S1·E3 joins file 501. */
    static const char *const join_paths[] = {"/tv/Show/S01E01-E02.mkv", "/tv/Show/S01E02.mkv",
                                             "/tv/Show/S01E01-E02.mkv"};
    fake_episode joined[3];
    memcpy(joined, split, sizeof joined);
    joined[2].file = 501;
    joined[2].date_added = joined[0].date_added;
    series.episodes = joined;
    series.file_paths = join_paths;
    series.stats = "joined";
    fake_sonarr_serve(&env->http, &series, 1);
    sync_now(core);
    CHECK_INT(mark_count(env), 1);
    CHECK(episode_unplayable(core, "tvdb:90:ep:9001"));
    CHECK(!episode_unplayable(core, "tvdb:90:ep:9002"));
    CHECK(episode_unplayable(core, "tvdb:90:ep:9003"));
    test_env_free(env);
}

static void test_a_series_whose_fetch_failed_keeps_its_marks(void)
{
    test_env *env = test_env_new();
    fake_series series;
    bs_core *core = start_with_show(env, &series);
    fail_first_episode(core);
    CHECK(row_unplayable(core, 0));

    /* Sonarr has a new file for S1·E1 now, but the Episode fetch fails:
     * the old Episodes are kept, and so is the mark. */
    fake_episode moved[3];
    memcpy(moved, two_part_eps, sizeof moved);
    moved[0].file = moved[1].file = 601;
    moved[0].date_added = moved[1].date_added = "2026-06-01T00:00:00Z";
    series.episodes = moved;
    series.stats = "upgraded";
    fake_sonarr_serve(&env->http, &series, 1);
    char *url = fake_sonarr_episodes_url(1);
    fake_http_fail(&env->http, url, BS_HTTP_TIMEOUT);
    size_t calls = fake_http_calls_to(&env->http, url);
    sync_now(core);
    CHECK(fake_http_calls_to(&env->http, url) > calls); /* it was asked, and failed */
    CHECK(row_unplayable(core, 0));
    CHECK(episode_unplayable(core, "tvdb:90:ep:9001") && episode_unplayable(core, "tvdb:90:ep:9002"));
    CHECK_INT(mark_count(env), 1);

    /* Once the fetch works the new file replaces the old one, and the mark goes. */
    fake_sonarr_serve(&env->http, &series, 1);
    sync_now(core);
    CHECK(!row_unplayable(core, 0));
    CHECK(!episode_unplayable(core, "tvdb:90:ep:9001") && !episode_unplayable(core, "tvdb:90:ep:9002"));
    CHECK_INT(mark_count(env), 0);
    free(url);
    test_env_free(env);
}

static void test_a_changed_path_mapping_drops_the_marks_made_under_the_old_one(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    fail_movie(core, 0);
    CHECK_INT(mark_count(env), 1);
    test_env_stop(env);

    /* The same rules again: the mark stays. */
    core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(mark_count(env), 1);
    test_env_stop(env);

    /* /movies now maps somewhere else. */
    char *other = bs_path_join(BS_PATH_POSIX, env->share_dir, "films");
    char *tv = bs_path_join(BS_PATH_POSIX, env->share_dir, "tv");
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n"
                              "[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n",
                              test_minimal_config, other, tv);
    test_env_mkdir(env, "share/films");
    CHECK(test_env_load_config(env, toml)->config != NULL);
    core = test_env_start(env);
    CHECK_INT(mark_count(env), 0); /* checked as the stores open, before any sync */
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(!grid_item(core, 0)->unplayable);
    free(toml);
    free(other);
    free(tv);
    test_env_free(env);
}

static void test_marks_are_read_once_until_a_mark_or_a_prune_changes_them(void)
{
    test_env *env = test_env_new();
    load_config(env);
    serve_movies(env, 2, "2026-01-01T00:00:00Z", 1000);
    fake_series series = {.tvdb = 90, .title = "Show", .year = 2025, .episodes = two_part_eps, .episode_count = 3};
    fake_sonarr_serve(&env->http, &series, 1);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    test_open_section(core, BS_RAIL_MOVIES);
    sqlite3 *db = bs_core_library_db(core);
    fail_movie(core, 0);
    CHECK(grid_item(core, 0)->unplayable);
    size_t reads = bs_library_unplayable_refreshes(db);

    /* A watched mark (Movie 02, from the grid's Menu). */
    focus_poster(core, 1);
    CHECK(menu_pick(core, "Mark watched"));
    CHECK(grid_item(core, 1)->watched && grid_item(core, 0)->unplayable);
    CHECK_INT(bs_library_unplayable_refreshes(db), reads);

    /* A playback save (Movie 02 plays and stops partway). */
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(grid_item(core, 0)->unplayable);
    CHECK_INT(bs_library_unplayable_refreshes(db), reads);

    /* A Follow State change (the Series grid's Menu), then the Movies again. */
    test_open_section(core, BS_RAIL_SERIES);
    CHECK(menu_pick(core, "Follow"));
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(grid_item(core, 0)->unplayable);
    CHECK_INT(bs_library_unplayable_refreshes(db), reads);

    /* A set: Movie 02 fails too. */
    fail_movie(core, 1);
    CHECK(grid_item(core, 1)->unplayable);
    CHECK_INT(bs_library_unplayable_refreshes(db), reads + 1);

    /* A clear: Movie 01 plays now. */
    focus_poster(core, 0);
    play(core, 0);
    loaded(core, 5400);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    press(core, BS_ACTION_BACK);
    CHECK(!grid_item(core, 0)->unplayable && grid_item(core, 1)->unplayable);
    CHECK_INT(bs_library_unplayable_refreshes(db), reads + 2);

    /* A sync that prunes nothing reads nothing; one that prunes does. */
    sync_now(core);
    CHECK(grid_item(core, 1)->unplayable);
    CHECK_INT(bs_library_unplayable_refreshes(db), reads + 2);
    serve_movies(env, 2, "2026-06-01T00:00:00Z", 2000);
    sync_now(core);
    CHECK(!grid_item(core, 1)->unplayable);
    CHECK_INT(mark_count(env), 0);
    CHECK_INT(bs_library_unplayable_refreshes(db), reads + 3);
    test_env_free(env);
}

/* Refuses every read of the unplayable table. */
static int refuse_marks(void *ctx, int action, const char *table, const char *column, const char *db,
                        const char *trigger)
{
    (void)ctx, (void)column, (void)db, (void)trigger;
    return action == SQLITE_READ && table && strcmp(table, "unplayable") == 0 ? SQLITE_DENY : SQLITE_OK;
}

/* A failed read of the marks is not kept as the truth: the next write of
 * any kind (here a Watch State change) reads them again, as before
 * ticket 105 (Codex R2D5, ticket 204). */
static void test_a_failed_read_of_the_marks_is_read_again_after_the_next_write(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 3);
    sqlite3 *db = bs_core_library_db(core);
    fail_movie(core, 0);
    CHECK(grid_item(core, 0)->unplayable);
    /* Movie 02 fails while the marks can't be read: the new mark is
     * written, the read after it fails. */
    sqlite3_set_authorizer(db, refuse_marks, NULL);
    fail_movie(core, 1);
    CHECK(!grid_item(core, 0)->unplayable && !grid_item(core, 1)->unplayable); /* unknown */
    sqlite3_set_authorizer(db, NULL, NULL);
    CHECK_INT(mark_count(env), 2);
    CHECK(!grid_item(core, 0)->unplayable && !grid_item(core, 1)->unplayable);
    /* Lookups with nothing written in between don't read again. */
    size_t reads = bs_library_unplayable_refreshes(db);
    CHECK(!bs_library_unplayable(db, BS_SUBJECT_MOVIE, "tmdb:1001", NULL));
    CHECK_INT(bs_library_unplayable_refreshes(db), reads);
    /* A Watch State change (Movie 03) is a write: the marks are read again. */
    focus_poster(core, 2);
    CHECK(menu_pick(core, "Mark watched"));
    const bs_model_item *watched = grid_item(core, 2), *a = grid_item(core, 0), *b = grid_item(core, 1);
    CHECK(watched && a && b);
    if (watched && a && b) {
        CHECK(watched->watched);
        CHECK(a->unplayable && b->unplayable);
    }
    CHECK_INT(bs_library_unplayable_refreshes(db), reads + 1);
    test_env_free(env);
}

/* ---- Partway through ------------------------------------------------------------------ */

static void test_a_failure_partway_saves_stops_and_marks_only_damage(void)
{
    static const struct {
        const char *error, *detail, *message;
        bool marks;
    } cases[] = {
        {"loading failed", "Invalid data found when processing input", DAMAGED, true},
        {"loading failed", "[vd] Failed to initialize a decoder for codec 'vvc'.",
         "bigscreen can't play this file's video format (vvc).", true},
        {"loading failed", "[ffmpeg] Input/output error", "The Media Share couldn't read this file.", false},
        {"something happened", NULL, "Couldn't play this file.", false},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        test_env *env = test_env_new();
        bs_core *core = start(env, 1);
        play(core, 0);
        loaded(core, 5400);
        event(core, BS_PLAYER_TIME_POS, 1234);
        end_file(core, BS_PLAYER_END_ERROR, cases[i].error, cases[i].detail);
        CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
        CHECK(!pb(core)->video);
        CHECK_STR(pb(core)->heading, "Playback stopped");
        CHECK_STR(pb(core)->message, cases[i].message);
        CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), 1234000); /* the last good position */
        CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
        press(core, BS_ACTION_SELECT);
        CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
        CHECK_STR(bs_model_focused(model(core))->lines[0], "Resume from 20:34");
        if (cases[i].marks)
            CHECK_STR(model(core)->info.unplayable, cases[i].message);
        else
            CHECK(model(core)->info.unplayable == NULL);
        test_env_free(env);
    }
}

static void test_an_early_end_after_a_read_error_is_a_stop_not_the_end(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 600);
    end_file(core, BS_PLAYER_END_EOF, NULL, "[ffmpeg] Input/output error");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(pb(core)->heading, "Playback stopped");
    CHECK_STR(pb(core)->message, "The Media Share couldn't read this file.");
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), 600000);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->info.unplayable == NULL);
    test_env_free(env);
}

/* PB-4: an early end of file is the stream stopping, whatever mpv logged
 * before it: never Damaged, never an Unplayable mark. The first line is
 * the harmless index warning an MKV logs at the start; the second a real
 * damage line, which still only says the read stopped when mpv itself
 * reported an end of file rather than an error. */
static void test_an_early_end_of_file_is_a_read_error_at_most(void)
{
    static const char *const details[] = {
        "[mkv] Discarding potentially broken or useless index.",
        "[ffmpeg/demuxer] matroska,webm: Invalid data found when processing input",
        "[vd] Failed to initialize a decoder for codec 'vvc'.",
    };
    for (size_t i = 0; i < sizeof details / sizeof *details; i++) {
        test_env *env = test_env_new();
        bs_core *core = start(env, 1);
        play(core, 0);
        loaded(core, 5400);
        event(core, BS_PLAYER_TIME_POS, 600);
        end_file(core, BS_PLAYER_END_EOF, NULL, details[i]);
        CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
        CHECK_STR(pb(core)->message, "The Media Share couldn't read this file.");
        CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), 600000);
        CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
        press(core, BS_ACTION_BACK);
        CHECK(model(core)->info.unplayable == NULL);
        test_env_free(env);
    }
}

/* PB-4: what mpv logs on a healthy file isn't damage: a busy demuxer
 * queue ("packet") and the index warning ("broken"). Each needle's true
 * positive still is. */
static void test_damage_is_told_by_damage_lines_only(void)
{
    static const struct {
        const char *detail;
        bs_failure reason;
    } cases[] = {
        {"[demux] Too many packets in the demuxer packet queues:", BS_FAILURE_UNKNOWN},
        {"[mkv] Discarding potentially broken or useless index.", BS_FAILURE_UNKNOWN},
        {"[ffmpeg/demuxer] matroska,webm: Invalid data found when processing input", BS_FAILURE_DAMAGED},
        {"[ffmpeg/video] h264: corrupted macroblock 12 34 (total_coeff=-1)", BS_FAILURE_DAMAGED},
        {"[ffmpeg/video] hevc: Invalid NAL unit size (1234 > 567).", BS_FAILURE_DAMAGED},
        {"[ffmpeg/video] h264: error while decoding MB 61 21, bytestream -5", BS_FAILURE_DAMAGED},
        {"[ffmpeg/demuxer] mov,mp4,m4a: stream 1, offset 0x1234: partial file (truncated)", BS_FAILURE_DAMAGED},
        {"[mkv] EBML element header too large", BS_FAILURE_DAMAGED},
        {"[ffmpeg/demuxer] matroska: Read beyond end of file", BS_FAILURE_DAMAGED},
        {"[ffmpeg/demuxer] parsing failed", BS_FAILURE_DAMAGED},
        {"[ffmpeg/audio] aac: Invalid packet size", BS_FAILURE_DAMAGED},
        {"[ffmpeg/video] mpeg2video: broken frame", BS_FAILURE_DAMAGED},
        {"[lavf] incomplete file", BS_FAILURE_DAMAGED},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        char *codec = NULL;
        bs_failure got = bs_failure_from_player("loading failed", cases[i].detail, &codec);
        if (got != cases[i].reason)
            fprintf(stderr, "  %s: %s, expected %s\n", cases[i].detail, bs_failure_id(got),
                    bs_failure_id(cases[i].reason));
        CHECK_INT(got, cases[i].reason);
        free(codec);
    }

    /* And partway through, as an error end: Couldn't play, no mark. */
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 600);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "[demux] Too many packets in the demuxer packet queues:");
    CHECK_STR(pb(core)->message, "Couldn't play this file.");
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->info.unplayable == NULL);
    test_env_free(env);
}

/* A 60 s clip ends 8 s after its last time-pos (87%, so not Watched by
 * the threshold, and not early): the end of the file marks it (PB-6). */
static void test_the_end_of_the_file_with_a_warning_is_still_the_end(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    loaded(core, 60);
    event(core, BS_PLAYER_TIME_POS, 52);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), NO_ROW);
    end_file(core, BS_PLAYER_END_EOF, NULL, "[mkv] Discarding potentially broken or useless index.");
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    test_env_free(env);
}

/* PB-2: a failure message with nobody there ends the session after
 * 30 min, its sentence kept as a Notice; any key restarts the time. The
 * Notice clears once the file plays. */
static void test_a_failure_message_times_out_into_a_notice(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 1234);
    end_file(core, BS_PLAYER_END_ERROR, "loading failed", "[ffmpeg] Input/output error");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    advance(env, 29 * 60000);
    press(core, BS_ACTION_UP); /* someone is there: the time starts again */
    advance(env, 29 * 60000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK(notice(core, "playback:tmdb:1001") == NULL);
    advance(env, 60000);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_OFF);
    CHECK_STR(notice(core, "playback:tmdb:1001"),
              "Playback of Movie 01 stopped: The Media Share couldn't read this file.");
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), 1234000);
    /* A start failure says "Couldn't play". */
    env->player.load_result = -1;
    press(core, BS_ACTION_SELECT);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    advance(env, 30 * 60000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_OFF);
    CHECK_STR(notice(core, "playback:tmdb:1001"), "Couldn't play Movie 01: bigscreen couldn't start its video player.");
    /* It plays now: the Notice goes. */
    env->player.load_result = 0;
    press(core, BS_ACTION_SELECT);
    loaded(core, 5400);
    CHECK(notice(core, "playback:tmdb:1001") == NULL);
    test_env_free(env);
}

/* ---- A slow or hung Media Share ---------------------------------------------------------- */

static void test_a_hung_check_waits_then_gives_up_and_back_always_works(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    char *dir = movies_dir(env);
    fake_fs_share(&env->fs, dir);
    fake_fs_hang(&env->fs, dir);
    play(core, 0);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING); /* the hold screen */
    CHECK(!pb(core)->waiting);
    CHECK_INT(fake_player_count(&env->player, "load"), 0);
    advance(env, 4999);
    CHECK(!pb(core)->waiting);
    advance(env, 1);
    CHECK(pb(core)->waiting); /* "Waiting for the Media Share…" */
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);

    /* Play again on the same share: no second check while the first is out. */
    size_t probes = env->fs.probe_count;
    press(core, BS_ACTION_SELECT);
    CHECK_INT(env->fs.probe_count, probes);
    CHECK(pb(core)->waiting);
    advance(env, 60000);
    char *sentence = bs_xasprintf(SHARE_GONE_PREFIX "%s.", dir);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(pb(core)->message, sentence);
    CHECK_STR(notice(core, "media-share"), sentence);
    CHECK_INT(fake_player_count(&env->player, "load"), 0);
    press(core, BS_ACTION_SELECT);
    CHECK(model(core)->info.unplayable == NULL);

    /* The share wakes up: the old check answers late (ignored but for the
     * Notice), and the next Play starts its own and plays. */
    fake_fs_unhang(&env->fs);
    fake_fs_release(&env->fs);
    CHECK(notice(core, "media-share") == NULL);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(env->fs.probe_count, probes + 1);
    CHECK_INT(fake_player_count(&env->player, "load"), 1);
    CHECK_INT(env->fs.share_sync_calls, 0);
    free(sentence);
    free(dir);
    test_env_free(env);
}

/* A hung check whose server is then found gone: classified when it is
 * released, as the share stands then, with no follow-up call. */
static void test_a_hung_check_that_ends_in_an_error_classifies_at_release(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    char *dir = movies_dir(env);
    fake_fs_share(&env->fs, dir);
    fake_fs_hang(&env->fs, dir);
    play(core, 0);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    fake_fs_fail(&env->fs, dir, EHOSTUNREACH);
    fake_fs_unhang(&env->fs);
    CHECK_INT(fake_fs_release(&env->fs), 1);
    char *sentence = bs_xasprintf(SHARE_GONE_PREFIX "%s.", dir);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(pb(core)->message, sentence);
    CHECK_STR(notice(core, "media-share"), sentence);
    CHECK_INT(fake_player_count(&env->player, "load"), 0);
    CHECK_INT(env->fs.classify_followups, 0);
    CHECK_INT(env->fs.share_sync_calls, 0);
    free(sentence);
    free(dir);
    test_env_free(env);
}

static void test_a_play_waiting_on_the_share_checks_its_file_once_it_answers(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 2);
    char *dir = movies_dir(env);
    fake_fs_share(&env->fs, dir);
    fake_fs_hang(&env->fs, dir);
    play(core, 0);
    press(core, BS_ACTION_BACK); /* gave up on Movie 01 */
    press(core, BS_ACTION_BACK);
    play(core, 1); /* Movie 02, same share */
    CHECK(pb(core)->waiting);
    CHECK_INT(env->fs.probe_count, 1);
    fake_fs_unhang(&env->fs);
    fake_fs_release(&env->fs); /* the first check answers: now Movie 02's own */
    CHECK_INT(env->fs.probe_count, 2);
    char *file = file_of(env, 2);
    CHECK_STR(env->fs.probes[1], file);
    CHECK(!pb(core)->waiting);
    CHECK_INT(fake_player_count(&env->player, "load"), 1);
    CHECK_CONTAINS(fake_player_last(&env->player, "load"), "m02.mkv");
    CHECK_INT(env->fs.share_sync_calls, 0);
    free(file);
    free(dir);
    test_env_free(env);
}

static void test_a_load_that_never_reaches_its_first_frame_gives_up_at_60_s(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    CHECK_INT(fake_player_count(&env->player, "load"), 1);
    advance(env, 5000);
    CHECK(pb(core)->waiting);
    advance(env, 55000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_CONTAINS(pb(core)->message, SHARE_GONE_PREFIX);
    CHECK_INT(fake_player_count(&env->player, "stop"), 1);
    test_env_free(env);
}

/* PB-15: the give-up's log line is built from the constant; the text a
 * person greps for stays "no answer for 60 s". */
static void test_the_give_up_log_line_reads_no_answer_for_60_s(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    play(core, 0);
    advance(env, 60000);
    bs_log_set_sink(NULL, NULL);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_CONTAINS(log_buf, "(no answer for 60 s)");
    test_env_free(env);
}

static void test_the_watchdog_spins_at_5_s_and_stops_at_60_s(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 600);
    cache_reading(core, true); /* the cache ran dry: mpv waits on the share */
    advance(env, 4999);
    CHECK(!pb(core)->waiting);
    advance(env, 1);
    CHECK(pb(core)->waiting); /* the spinner over the last frame */
    CHECK(pb(core)->video);
    event(core, BS_PLAYER_TIME_POS, 600.5); /* it moves again */
    CHECK(!pb(core)->waiting);
    advance(env, 5000);
    CHECK(pb(core)->waiting);
    advance(env, 54999);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    advance(env, 1);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_MESSAGE);
    CHECK_STR(pb(core)->heading, "Playback stopped");
    CHECK_CONTAINS(pb(core)->message, SHARE_GONE_PREFIX);
    CHECK_INT(fake_player_count(&env->player, "stop"), 1);
    CHECK(notice(core, "media-share") != NULL);
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), 600500);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK(model(core)->info.unplayable == NULL); /* the share's fault, not the file's */
    test_env_free(env);
}

static void test_the_watchdog_ignores_pauses_and_a_full_cache(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 600);
    cache_reading(core, false); /* idle: the cache is full */
    advance(env, 70000);
    CHECK(!pb(core)->waiting);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    cache_reading(core, true);
    press(core, BS_ACTION_SELECT); /* pause */
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_PAUSE, .flag = true});
    advance(env, 70000);
    CHECK(!pb(core)->waiting);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    test_env_free(env);
}

static void test_back_works_while_waiting_mid_play(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, 1);
    play(core, 0);
    loaded(core, 5400);
    event(core, BS_PLAYER_TIME_POS, 600);
    cache_reading(core, true);
    advance(env, 6000);
    CHECK(pb(core)->waiting);
    press(core, BS_ACTION_BACK); /* the overlay isn't up: Back asks */
    ANSWER_STOP(core);           /* Stop */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(fake_player_count(&env->player, "stop"), 1);
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), 600000);
    test_env_free(env);
}

int main(void)
{
    RUN(test_each_file_check_reason_is_one_sentence_with_its_detail);
    RUN(test_an_empty_mount_point_is_the_share_being_unavailable_not_a_missing_file);
    RUN(test_an_unavailable_share_raises_the_notice_and_marks_nothing);
    RUN(test_a_start_check_that_times_out_never_asks_the_share_again);
    RUN(test_on_windows_the_message_and_notice_show_backslashes);
    RUN(test_on_windows_the_play_log_line_shows_backslashes);
    RUN(test_a_share_that_needs_a_sign_in_says_so_on_play);
    RUN(test_each_player_reason_at_the_start);
    RUN(test_setting_a_mark_reloads_home_and_not_the_grids);
    RUN(test_a_mark_shows_on_the_poster_and_page_and_play_clears_it);
    RUN(test_an_upgraded_file_starts_clean);
    RUN(test_unplayable_movies_leave_continue_watching_and_recently_added);
    RUN(test_an_unplayable_episode_keeps_its_next_up_card_with_the_mark);
    RUN(test_a_mark_whose_file_was_replaced_is_deleted_by_the_next_sync);
    RUN(test_a_mark_whose_title_left_the_catalog_is_deleted_by_the_next_sync);
    RUN(test_a_mark_on_a_multi_episode_file_shows_on_every_episode_of_it);
    RUN(test_an_episode_leaving_or_joining_a_marked_file_follows_it_at_the_next_sync);
    RUN(test_a_series_whose_fetch_failed_keeps_its_marks);
    RUN(test_a_changed_path_mapping_drops_the_marks_made_under_the_old_one);
    RUN(test_marks_are_read_once_until_a_mark_or_a_prune_changes_them);
    RUN(test_a_failed_read_of_the_marks_is_read_again_after_the_next_write);
    RUN(test_a_failure_partway_saves_stops_and_marks_only_damage);
    RUN(test_an_early_end_after_a_read_error_is_a_stop_not_the_end);
    RUN(test_an_early_end_of_file_is_a_read_error_at_most);
    RUN(test_damage_is_told_by_damage_lines_only);
    RUN(test_the_end_of_the_file_with_a_warning_is_still_the_end);
    RUN(test_a_failure_message_times_out_into_a_notice);
    RUN(test_a_hung_check_waits_then_gives_up_and_back_always_works);
    RUN(test_a_hung_check_that_ends_in_an_error_classifies_at_release);
    RUN(test_a_play_waiting_on_the_share_checks_its_file_once_it_answers);
    RUN(test_a_load_that_never_reaches_its_first_frame_gives_up_at_60_s);
    RUN(test_the_give_up_log_line_reads_no_answer_for_60_s);
    RUN(test_the_watchdog_spins_at_5_s_and_stops_at_60_s);
    RUN(test_the_watchdog_ignores_pauses_and_a_full_cache);
    RUN(test_back_works_while_waiting_mid_play);
    return test_report();
}
