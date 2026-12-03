/* Episode playback and Auto-play (ticket 14): Episodes play from the Series
 * page through Path Mapping with an "S1·E1 · Title" heading; a
 * multi-episode file saves and marks every Episode it covers; the Next
 * Episode prompt at a credits chapter with its 10 s countdown, else for
 * the last credits_fallback counting down to the end of the file (ticket
 * 48), OK and Back; Auto-play to the next regular
 * Episode by number (after a multi-episode file's last one); the
 * end-of-Season screen, the missing screen, specials, "Still watching?"
 * and its reset; the mid-Episode Next Episode button; no display restore
 * between Auto-played Episodes; auto_play = false; and where focus lands
 * on the Series page afterwards. Actions, scripted Player events and Clock
 * advances in; the Player's and the display's commands, the Screen Model
 * and state.db out. */
#include "series_helpers.h"

#include "core/core_internal.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/timefmt.h"

#define FILM (24000.0 / 1001.0)
#define DURATION 2700.0 /* 45 min */

/* Tall Pines (tvdb 500):
 *   S1·E1–E3   files (E3 ends Season 1)
 *   S2·E1      file
 *   S2·E2–E3   one multi-episode file
 *   S2·E4      file
 *   S2·E5      aired, no file (Missing)
 *   S2·E6      file (ends Season 2)
 *   S3·E1      aired, no file: no playable next Season
 *   S0·E1      a special with a file */
static const fake_episode pines_eps[] = {
    {0, 1, 5901, "Making Of", "2025-01-01T02:00:00Z", 91, NULL, 20},
    {1, 1, 5101, "Arrival", "2025-01-01T02:00:00Z", 51, NULL, 45},
    {1, 2, 5102, "Second Growth", "2025-01-08T02:00:00Z", 52, NULL, 45},
    {1, 3, 5103, "First Frost", "2025-01-15T02:00:00Z", 53, NULL, 45},
    {2, 1, 5201, "Thaw", "2026-01-01T02:00:00Z", 61, NULL, 45},
    {2, 2, 5202, "Two Rivers I", "2026-01-08T02:00:00Z", 62, NULL, 45},
    {2, 3, 5203, "Two Rivers II", "2026-01-08T02:00:00Z", 62, NULL, 45},
    {2, 4, 5204, "Smoke", "2026-01-15T02:00:00Z", 64, NULL, 45},
    {2, 5, 5205, "Lost Trail", "2026-01-22T02:00:00Z", 0, NULL, 45},
    {2, 6, 5206, "Clearing", "2026-01-29T02:00:00Z", 66, NULL, 45},
    {3, 1, 5301, "New Growth", "2026-10-20T02:00:00Z", 0, NULL, 45},
};

/* Long Haul (tvdb 600): S1·E1–E6, all with files. */
static const fake_episode haul_eps[] = {
    {1, 1, 6101, "One", "2025-03-01T02:00:00Z", 71, NULL, 45},
    {1, 2, 6102, "Two", "2025-03-08T02:00:00Z", 72, NULL, 45},
    {1, 3, 6103, "Three", "2025-03-15T02:00:00Z", 73, NULL, 45},
    {1, 4, 6104, "Four", "2025-03-22T02:00:00Z", 74, NULL, 45},
    {1, 5, 6105, "Five", "2025-03-29T02:00:00Z", 75, NULL, 45},
    {1, 6, 6106, "Six", "2025-04-05T02:00:00Z", 76, NULL, 45},
};

/* Ridge Line (tvdb 700, ticket 45): S1·E1, S2·E1–E2, S3·E1–E2, all with
 * files, so the end of Season 2 offers S3·E1. */
static const fake_episode ridge_eps[] = {
    {1, 1, 7101, "Start", "2025-05-01T02:00:00Z", 81, NULL, 45},
    {2, 1, 7201, "Climb", "2025-06-01T02:00:00Z", 82, NULL, 45},
    {2, 2, 7202, "Summit", "2025-06-08T02:00:00Z", 83, NULL, 45},
    {3, 1, 7301, "Descent", "2025-07-01T02:00:00Z", 84, NULL, 45},
    {3, 2, 7302, "Valley", "2025-07-08T02:00:00Z", 85, NULL, 45},
};

static fake_series library[] = {
    {.id = 1, .tvdb = 500, .title = "Tall Pines", .year = 2025, .poster = "p", .fanart = "f", .clearlogo = "c",
     .episodes = pines_eps, .episode_count = sizeof pines_eps / sizeof pines_eps[0]},
    {.id = 2, .tvdb = 600, .title = "Long Haul", .year = 2025, .episodes = haul_eps,
     .episode_count = sizeof haul_eps / sizeof haul_eps[0]},
    {.id = 3, .tvdb = 700, .title = "Ridge Line", .year = 2025, .episodes = ridge_eps,
     .episode_count = sizeof ridge_eps / sizeof ridge_eps[0]},
};

#define PINES "tvdb:500"
#define HAUL "tvdb:600"
#define EP(tvdb) "tvdb:500:ep:" #tvdb
#define HAUL_EP(tvdb) "tvdb:600:ep:" #tvdb
#define RIDGE "tvdb:700"

/* ---- Driving it ------------------------------------------------------------ */

/* The minimal config with Sonarr's /tv mapped to the stand-in share, and
 * `playback` lines in [playback]. Every file the fixture names is on it. */
static bs_core *start_with(test_env *env, const char *playback, size_t series_count)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n[playback]\n%s\n", test_minimal_config,
                              env->share_dir, playback ? playback : "");
    const bs_config_result *r = test_env_load_config(env, toml);
    CHECK(r->config != NULL);
    free(toml);
    for (size_t s = 0; s < series_count; s++)
        for (size_t i = 0; i < library[s].episode_count; i++) {
            const fake_episode *e = &library[s].episodes[i];
            if (!e->file)
                continue;
            char *rel = bs_xasprintf("share/%s/S%02dE%02d.mkv", library[s].title, e->season, e->number);
            test_env_write(env, rel, "not really a video", 0644);
            free(rel);
        }
    return start_with_series(env, library, series_count);
}

static bs_core *start(test_env *env, const char *playback) { return start_with(env, playback, 2); }

static const bs_model_playback *pb(bs_core *core) { return &model(core)->playback; }

static void event(bs_core *core, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number});
}

/* What mpv sends once a file is open: its chapters (credits_at > 0 adds an
 * "End Credits" chapter there, after "Opening Credits" at 0 and "Story" at
 * 60 s), its duration, then the first frame. */
static void loaded_full(bs_core *core, double credits_at, double fps)
{
    if (credits_at > 0) {
        bs_player_chapter list[] = {{0, "Opening Credits"}, {60, "Story"}, {credits_at, "End Credits"}};
        bs_core_on_player_event(core,
                                &(bs_player_event){.kind = BS_PLAYER_CHAPTER_LIST, .chapters = list, .chapter_count = 3});
    }
    event(core, BS_PLAYER_DURATION, DURATION);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080, .fps = fps});
}

static void loaded(bs_core *core, double credits_at) { loaded_full(core, credits_at, 0); }

/* A file of `duration` seconds with no chapters at all. */
static void loaded_bare(bs_core *core, double duration)
{
    event(core, BS_PLAYER_DURATION, duration);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});
}

static void play_to(bs_core *core, double s)
{
    event(core, BS_PLAYER_TIME_POS, s);
    event(core, BS_PLAYER_PERCENT_POS, s * 100.0 / DURATION);
}

static void eof(bs_core *core)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = BS_PLAYER_END_EOF});
}

static void advance(test_env *env, int64_t ms)
{
    fake_clock_advance(&env->clock, ms);
    int64_t due = bs_core_next_deadline_ms(env->core);
    if (due >= 0 && env->clock.monotonic_ms >= due)
        bs_core_tick(env->core);
}

/* One second at a time, so every deadline on the way runs. */
static void advance_s(test_env *env, int seconds)
{
    for (int i = 0; i < seconds; i++)
        advance(env, 1000);
}

/* The path the Player was last asked to load, from the share on. */
static const char *loaded_file(test_env *env)
{
    const char *load = fake_player_last(&env->player, "load ");
    const char *at = load ? strstr(load, env->share_dir) : NULL;
    return at ? at + strlen(env->share_dir) : load;
}

/* Opens a Series page and presses its main button. */
static void play_main(bs_core *core, const char *series)
{
    CHECK(open_series(core, series));
    CHECK(focused_section(core) == BS_SECTION_BUTTONS);
    press(core, BS_ACTION_SELECT);
}

static void play_row(bs_core *core, const char *series, const char *tab, const char *code)
{
    CHECK(open_series(core, series));
    CHECK(focus_row(core, tab, code));
    press(core, BS_ACTION_SELECT);
}

static int64_t resume_of(test_env *env, const char *key)
{
    return state_int(env, "SELECT resume_ms FROM watch_state WHERE key = ?1", key);
}

static int64_t activity_of(test_env *env, const char *key)
{
    return state_int(env, "SELECT last_activity_ms FROM series_state WHERE key = ?1", key);
}

/* The playback screen's BUTTONS section (the overlay's, or an end screen's). */
static const bs_model_section *buttons(bs_core *core) { return bs_model_find_section(model(core), BS_SECTION_BUTTONS); }

/* Shows the overlay on the buttons and moves to the last one. */
static const char *focus_last_overlay_button(bs_core *core)
{
    press(core, BS_ACTION_DOWN);
    for (int i = 0; i < 6; i++)
        press(core, BS_ACTION_RIGHT);
    return focused_line(core);
}

/* ---- Episodes play --------------------------------------------------------------- */

static void test_an_episode_plays_through_path_mapping_with_its_heading(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E01.mkv start=0 paused");
    CHECK_INT(pb(core)->subject.kind, BS_SUBJECT_EPISODE);
    CHECK_STR(pb(core)->subject.key, EP(5101));
    CHECK_STR(pb(core)->title, "S1·E1 · Arrival");
    /* The hold screen carries the Series' art. */
    CHECK(model(core)->info.images[BS_IMAGE_FANART] != NULL);
    loaded(core, 0);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_an_episode_resumes_and_marks_watched_at_the_threshold(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, EP(5101)), 600000);
    CHECK(activity_of(env, PINES) > 0);
    CHECK_STR(main_label(core), "Play S1·E1");
    press(core, BS_ACTION_SELECT);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E01.mkv start=595 paused");
    loaded(core, 0);
    play_to(core, 2500); /* past 90% */
    CHECK_INT(watched_of(env, EP(5101)), 1);
    test_env_free(env);
}

static void test_a_multi_episode_file_plays_once_and_tracks_every_episode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 2", "S2·E2–E3");
    CHECK_STR(pb(core)->title, "S2·E2–E3 · Two Rivers I");
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    loaded(core, 0);
    play_to(core, 900);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, EP(5202)), 900000);
    CHECK_INT(resume_of(env, EP(5203)), 900000);
    CHECK(focus_row(core, "Season 2", "S2·E2–E3"));
    press(core, BS_ACTION_SELECT);
    loaded(core, 0);
    play_to(core, 2500);
    CHECK_INT(watched_of(env, EP(5202)), 1);
    CHECK_INT(watched_of(env, EP(5203)), 1);
    CHECK(activity_of(env, PINES) > 0);
    test_env_free(env);
}

/* X-2: a multi-episode file's save is one transaction, so when one of its
 * Episodes can't be written neither keeps a Resume Point. */
static void test_a_multi_episode_save_is_all_or_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    CHECK(sqlite3_exec(bs_core_library_db(core),
                       "CREATE TEMP TRIGGER refuse_e3 BEFORE INSERT ON state.watch_state"
                       " WHEN NEW.key = '" EP(5203) "' BEGIN SELECT RAISE(ABORT, 'refused by the test'); END",
                       NULL, NULL, NULL) == SQLITE_OK);
    play_row(core, PINES, "Season 2", "S2·E2–E3");
    loaded(core, 0);
    play_to(core, 900);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK(resume_of(env, EP(5202)) != 900000);
    CHECK(resume_of(env, EP(5203)) != 900000);
    /* With the Episode writable again, the next save stores both. */
    CHECK(sqlite3_exec(bs_core_library_db(core), "DROP TRIGGER temp.refuse_e3", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(focus_row(core, "Season 2", "S2·E2–E3"));
    press(core, BS_ACTION_SELECT);
    loaded(core, 0);
    play_to(core, 1200);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, EP(5202)), 1200000);
    CHECK_INT(resume_of(env, EP(5203)), 1200000);
    test_env_free(env);
}

/* Counts the log lines saying a mark failed (PB-19). */
static int mark_errors;

static void count_mark_errors(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self, (void)level, (void)module;
    if (strstr(message, "marking") && strstr(message, "watched"))
        mark_errors++;
}

/* PB-19: a multi-episode file's mark is one transaction; when one of its
 * Episodes can't be marked, neither is, and the mark isn't tried again on
 * every time-pos, only after the next periodic save. */
static void test_a_multi_episode_mark_is_all_or_nothing_and_waits_for_the_next_save(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 2", "S2·E2–E3");
    loaded(core, 0);
    play_to(core, 900);
    advance_s(env, 10); /* both rows exist */
    CHECK(sqlite3_exec(bs_core_library_db(core),
                       "CREATE TEMP TRIGGER refuse_e3_ins BEFORE INSERT ON state.watch_state"
                       " WHEN NEW.key = '" EP(5203) "' AND NEW.watched = 1"
                       " BEGIN SELECT RAISE(ABORT, 'refused by the test'); END;"
                       "CREATE TEMP TRIGGER refuse_e3_upd BEFORE UPDATE ON state.watch_state"
                       " WHEN NEW.key = '" EP(5203) "' AND NEW.watched = 1"
                       " BEGIN SELECT RAISE(ABORT, 'refused by the test'); END;",
                       NULL, NULL, NULL) == SQLITE_OK);
    mark_errors = 0;
    bs_log_set_sink(count_mark_errors, NULL);
    for (int s = 2500; s < 2505; s++)
        play_to(core, s); /* past 90% */
    bs_log_set_sink(NULL, NULL);
    CHECK_INT(mark_errors, 1);
    CHECK_INT(watched_of(env, EP(5202)), 0);
    CHECK_INT(watched_of(env, EP(5203)), 0);
    CHECK(sqlite3_exec(bs_core_library_db(core), "DROP TRIGGER temp.refuse_e3_ins; DROP TRIGGER temp.refuse_e3_upd",
                       NULL, NULL, NULL) == SQLITE_OK);
    play_to(core, 2506);
    CHECK_INT(watched_of(env, EP(5202)), 0); /* not before the next save */
    advance_s(env, 10);
    play_to(core, 2516);
    CHECK_INT(watched_of(env, EP(5202)), 1);
    CHECK_INT(watched_of(env, EP(5203)), 1);
    test_env_free(env);
}

/* PB-3: an end of file 10 min into 45 with nothing logged (a read mpv
 * turned into an EOF, a truncated file) is not the end: nothing is marked,
 * nothing Auto-plays, the Resume Point is saved and the page comes back
 * with no message. */
static void test_an_early_end_of_file_never_marks_watched_or_auto_plays(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, HAUL);
    loaded(core, 0);
    play_to(core, 600);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_OFF);
    CHECK_INT(watched_of(env, HAUL_EP(6101)), 0);
    CHECK_INT(resume_of(env, HAUL_EP(6101)), 600000);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    CHECK_STR(main_label(core), "Play S1·E1");
    test_env_free(env);
}

/* PB-5: the scrub overshoots to 95% (Watched, the Resume Point cleared)
 * and comes straight back; watching on to 50% and stopping keeps that as
 * the Resume Point. Watched stays. */
static void test_a_seek_past_the_threshold_and_back_keeps_the_resume_point(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, HAUL);
    loaded(core, 0);
    play_to(core, 800);
    advance(env, 10000);
    CHECK_INT(resume_of(env, HAUL_EP(6101)), 800000);
    play_to(core, DURATION * 0.95);
    CHECK_INT(watched_of(env, HAUL_EP(6101)), 1);
    CHECK_INT(resume_of(env, HAUL_EP(6101)), -1);
    play_to(core, 810);
    play_to(core, 1350);
    advance(env, 10000);
    CHECK_INT(resume_of(env, HAUL_EP(6101)), 1350000);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(resume_of(env, HAUL_EP(6101)), 1350000);
    CHECK_INT(watched_of(env, HAUL_EP(6101)), 1);
    CHECK_STR(main_label(core), "Play S1·E2"); /* the Series page's rule: a Watched Episode is done */
    test_env_free(env);
}

/* ---- The Next Episode prompt --------------------------------------------------- */

static void test_the_prompt_comes_at_the_credits_chapter_and_counts_down_to_auto_play(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 2400);
    play_to(core, 30); /* "Opening Credits" never prompts */
    CHECK(!pb(core)->prompt);
    play_to(core, 2399);
    CHECK(!pb(core)->prompt);
    play_to(core, 2400);
    CHECK(pb(core)->prompt);
    CHECK_STR(pb(core)->prompt_label, "Next episode · S1·E2 · Second Growth");
    CHECK_INT(pb(core)->countdown_s, 10);
    advance(env, 1000);
    CHECK_INT(pb(core)->countdown_s, 9);
    advance_s(env, 8);
    CHECK_INT(pb(core)->countdown_s, 1);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    advance(env, 1000);
    /* Auto-play: the current Episode is done, the next one loads. */
    CHECK_INT(fake_player_count(&env->player, "stop"), 1);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    CHECK_INT(watched_of(env, EP(5101)), 1);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    CHECK_STR(pb(core)->title, "S1·E2 · Second Growth");
    CHECK(!pb(core)->prompt);
    test_env_free(env);
}

/* Ticket 48: without a credits chapter the prompt takes the last 15 s and
 * counts down with the file, so Auto-play comes at its end, never before. */
static void test_without_a_credits_chapter_the_prompt_takes_the_last_15_s_to_the_end(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 0);
    play_to(core, DURATION - 30); /* where it came before */
    CHECK(!pb(core)->prompt);
    play_to(core, DURATION - 15.1);
    CHECK(!pb(core)->prompt);
    play_to(core, DURATION - 15);
    CHECK(pb(core)->prompt);
    CHECK_STR(pb(core)->prompt_label, "Next episode · S1·E2 · Second Growth");
    CHECK_INT(pb(core)->countdown_s, 15);
    CHECK_INT(pb(core)->countdown_total_s, 15);
    advance_s(env, 60); /* the clock alone moves nothing */
    CHECK_INT(pb(core)->countdown_s, 15);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    play_to(core, DURATION - 9.5);
    CHECK_INT(pb(core)->countdown_s, 10);
    play_to(core, DURATION - 0.2);
    CHECK_INT(pb(core)->countdown_s, 1);
    CHECK_INT(pb(core)->countdown_total_s, 15);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    CHECK_INT(fake_player_count(&env->player, "stop"), 0);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    CHECK_INT(watched_of(env, EP(5101)), 1);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_STR(pb(core)->title, "S1·E2 · Second Growth");
    test_env_free(env);
}

/* The report: Ancient Aliens, 2642 s with no chapters, lost its last 30 s. */
static void test_a_2642_s_episode_without_chapters_plays_to_its_end(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded_bare(core, 2642);
    event(core, BS_PLAYER_TIME_POS, 2612);
    CHECK(!pb(core)->prompt);
    event(core, BS_PLAYER_TIME_POS, 2626.9);
    CHECK(!pb(core)->prompt);
    event(core, BS_PLAYER_TIME_POS, 2627);
    CHECK(pb(core)->prompt);
    CHECK_INT(pb(core)->countdown_s, 15);
    for (int s = 2628; s <= 2641; s++) {
        advance(env, 1000);
        event(core, BS_PLAYER_TIME_POS, s);
        CHECK_INT(pb(core)->countdown_s, 2642 - s);
    }
    advance_s(env, 5); /* mpv still on the last frames */
    CHECK_INT(pb(core)->countdown_s, 1);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    test_env_free(env);
}

/* A file under twice the window prompts from its half, counting what's left. */
static void test_a_short_file_without_chapters_prompts_from_its_half(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded_bare(core, 20);
    event(core, BS_PLAYER_TIME_POS, 9.9);
    CHECK(!pb(core)->prompt);
    event(core, BS_PLAYER_TIME_POS, 10);
    CHECK(pb(core)->prompt);
    CHECK_INT(pb(core)->countdown_s, 10);
    CHECK_INT(pb(core)->countdown_total_s, 10);
    advance_s(env, 30);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    test_env_free(env);
}

/* Ticket 48 leaves a credits chapter as it was: 10 s, then Auto-play,
 * even with the file still running. */
static void test_a_credits_chapter_still_auto_plays_after_10_s_before_the_end(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, DURATION - 60);
    play_to(core, DURATION - 60);
    CHECK(pb(core)->prompt);
    CHECK_INT(pb(core)->countdown_s, 10);
    CHECK_INT(pb(core)->countdown_total_s, 10);
    play_to(core, DURATION - 55); /* the picture moving doesn't move it */
    CHECK_INT(pb(core)->countdown_s, 10);
    advance_s(env, 9);
    CHECK_INT(pb(core)->countdown_s, 1);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    advance(env, 1000);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    CHECK_INT(watched_of(env, EP(5101)), 1);
    test_env_free(env);
}

/* Seeking back before the prompt hides it, and crossing again shows it
 * afresh, with or without a credits chapter. */
static void test_seeking_back_hides_the_prompt_in_both_modes(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 2400);
    play_to(core, 2400);
    advance_s(env, 4);
    CHECK_INT(pb(core)->countdown_s, 6);
    play_to(core, 1000);
    CHECK(!pb(core)->prompt);
    advance_s(env, 30);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    play_to(core, 2405);
    CHECK(pb(core)->prompt);
    CHECK_INT(pb(core)->countdown_s, 10); /* restarted */
    test_env_free(env);

    env = test_env_new();
    core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 0);
    play_to(core, DURATION - 12);
    CHECK_INT(pb(core)->countdown_s, 12);
    play_to(core, 1000);
    CHECK(!pb(core)->prompt);
    play_to(core, DURATION - 8);
    CHECK(pb(core)->prompt);
    CHECK_INT(pb(core)->countdown_s, 8);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    test_env_free(env);
}

/* Without a credits chapter, Back dismisses it and the file ends to the
 * page; pausing holds its countdown with the picture. */
static void test_without_a_credits_chapter_back_and_pause_behave_as_with_one(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 0);
    play_to(core, DURATION - 10);
    CHECK(pb(core)->prompt);
    press(core, BS_ACTION_BACK);
    CHECK(!pb(core)->prompt);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    play_to(core, DURATION - 5);
    CHECK(!pb(core)->prompt); /* a dismissal sticks for the file */
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    test_env_free(env);

    env = test_env_new();
    core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 0);
    play_to(core, DURATION - 7);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    advance_s(env, 60);
    CHECK(pb(core)->prompt);
    CHECK_INT(pb(core)->countdown_s, 7);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    advance_s(env, 60);
    CHECK_INT(pb(core)->countdown_s, 7);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    test_env_free(env);
}

static void test_the_credits_fallback_comes_from_the_config(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "credits_fallback = \"2m\"");
    play_main(core, PINES);
    loaded(core, 0);
    play_to(core, DURATION - 121);
    CHECK(!pb(core)->prompt);
    play_to(core, DURATION - 120);
    CHECK(pb(core)->prompt);
    test_env_free(env);
}

static void test_ok_on_the_prompt_plays_the_next_episode_now(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 2400);
    play_to(core, 2410);
    CHECK(pb(core)->prompt);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    CHECK_INT(watched_of(env, EP(5101)), 1);
    CHECK(!fake_player_last(&env->player, "pause yes")); /* OK didn't pause first */
    test_env_free(env);
}

static void test_back_dismisses_the_prompt_and_the_file_ends_to_the_series_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 2400);
    play_to(core, 2410);
    press(core, BS_ACTION_BACK);
    CHECK(!pb(core)->prompt);
    CHECK_INT(top_kind(core), BS_SCREEN_playback); /* still playing the credits */
    advance_s(env, 15);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    test_env_free(env);
}

static void test_the_countdown_holds_while_paused(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 2400);
    play_to(core, 2400);
    advance_s(env, 3);
    CHECK_INT(pb(core)->countdown_s, 7);
    press(core, BS_ACTION_PLAY_PAUSE);
    advance_s(env, 30);
    CHECK_INT(pb(core)->countdown_s, 7);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    press(core, BS_ACTION_PLAY_PAUSE);
    advance_s(env, 7);
    CHECK_INT(fake_player_count(&env->player, "load "), 2);
    test_env_free(env);
}

/* Ticket 68: "Stop watching?" (from the stop key; Back would dismiss the
 * prompt) holds the countdown; Keep watching lets it run on, and the
 * Auto-play that follows asks nothing. */
static void test_the_countdown_holds_while_stop_watching_is_up(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 2400);
    play_to(core, 2400);
    advance_s(env, 3);
    CHECK_INT(pb(core)->countdown_s, 7);
    press(core, BS_ACTION_STOP);
    CHECK(model(core)->overlay.active);
    CHECK_STR(model(core)->overlay.title, "Stop watching?");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    advance_s(env, 60);
    CHECK_INT(pb(core)->countdown_s, 7);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    /* Even if the Player plays on under it (unpaused from elsewhere), the
     * countdown doesn't fire while the dialog is up. */
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_PAUSE, .flag = false});
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK(bs_core_next_deadline_ms(core) < 0 || bs_core_next_deadline_ms(core) > env->clock.monotonic_ms + 7000);
    advance_s(env, 60);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    CHECK(model(core)->overlay.active);
    press(core, BS_ACTION_SELECT); /* Keep watching */
    CHECK(!model(core)->overlay.active);
    advance_s(env, 1);
    CHECK_INT(fake_player_count(&env->player, "load "), 2);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK(!model(core)->overlay.active);
    test_env_free(env);
}

static void test_the_end_of_the_file_during_the_countdown_auto_plays_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, DURATION - 5); /* its 10 s outlast the file */
    play_to(core, DURATION - 5);
    CHECK(pb(core)->prompt);
    CHECK_INT(pb(core)->countdown_s, 10);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    test_env_free(env);
}

static void test_after_a_multi_episode_file_auto_play_continues_after_its_last_episode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 2", "S2·E2–E3");
    loaded(core, 0);
    play_to(core, DURATION - 15);
    CHECK_STR(pb(core)->prompt_label, "Next episode · S2·E4 · Smoke");
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S02E04.mkv start=0 paused");
    CHECK_INT(watched_of(env, EP(5202)), 1);
    CHECK_INT(watched_of(env, EP(5203)), 1);
    test_env_free(env);
}

static void test_an_auto_played_episode_resumes_from_its_resume_point(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E2");
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK(focus_row(core, "Season 1", "S1·E1"));
    press(core, BS_ACTION_SELECT);
    loaded(core, 0);
    play_to(core, DURATION - 2);
    eof(core);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=595 paused");
    test_env_free(env);
}

/* ---- Where Auto-play stops -------------------------------------------------- */

static void test_a_season_boundary_offers_the_next_season_without_crossing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E3");
    loaded(core, 2400);
    play_to(core, 2500);
    CHECK(!pb(core)->prompt); /* no countdown across a Season */
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_END);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_SEASON);
    CHECK_STR(pb(core)->end_title, "End of Season 1");
    CHECK(!pb(core)->video);
    CHECK(model(core)->info.images[BS_IMAGE_FANART] != NULL); /* over the dimmed fanart */
    CHECK_LABELS(buttons(core), "Play S2·E1");
    CHECK_STR(focused_line(core), "Play S2·E1");
    CHECK_INT(pb(core)->countdown_s, 0);
    advance_s(env, 60);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_END);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(loaded_file(env), "/Tall Pines/S02E01.mkv start=0 paused");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    test_env_free(env);
}

static void test_back_on_the_end_of_season_screen_returns_to_the_series_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E3");
    loaded(core, 0);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_SEASON);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_OFF);
    test_env_free(env);
}

static void test_with_no_playable_next_season_the_end_returns_to_the_series_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 2", "S2·E6");
    loaded(core, 0);
    play_to(core, DURATION - 5);
    CHECK(!pb(core)->prompt);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    test_env_free(env);
}

static void test_a_missing_next_episode_ends_on_the_missing_screen(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 2", "S2·E4");
    loaded(core, 0);
    play_to(core, DURATION - 5);
    CHECK(!pb(core)->prompt);
    eof(core);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_END);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_MISSING);
    CHECK_STR(pb(core)->end_title, "S2·E5 missing");
    CHECK(!buttons(core) || buttons(core)->item_count == 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    test_env_free(env);
}

static void test_specials_never_auto_play(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Specials", "S0·E1");
    CHECK_STR(pb(core)->title, "S0·E1 · Making Of");
    loaded(core, 0);
    play_to(core, DURATION - 5);
    CHECK(!pb(core)->prompt);
    /* No Next Episode button after a special either. */
    CHECK_STR(focus_last_overlay_button(core), "Subtitles");
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(fake_player_count(&env->player, "load "), 1);
    test_env_free(env);
}

static void test_auto_play_off_turns_it_all_off(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "auto_play = false");
    play_row(core, PINES, "Season 1", "S1·E3");
    loaded(core, 0);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page); /* no end-of-Season screen */
    play_row(core, PINES, "Season 1", "S1·E1");
    loaded(core, 2400);
    play_to(core, 2500);
    CHECK(!pb(core)->prompt);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(fake_player_count(&env->player, "load "), 2);
    test_env_free(env);
}

/* ---- "Still watching?" --------------------------------------------------------- */

/* Plays the current Episode to its end with no input. */
static void watch_to_the_end(bs_core *core)
{
    loaded(core, 0);
    play_to(core, DURATION - 1);
    eof(core);
}

static void test_still_watching_after_three_auto_plays_with_no_input(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, HAUL);
    watch_to_the_end(core); /* E1, chosen */
    watch_to_the_end(core); /* E2, Auto-play 1 */
    watch_to_the_end(core); /* E3, Auto-play 2 */
    CHECK_STR(pb(core)->title, "S1·E4 · Four"); /* Auto-play 3 */
    loaded(core, 0);
    play_to(core, DURATION - 5);
    CHECK(!pb(core)->prompt); /* no countdown: it waits */
    eof(core);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_END);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_STILL_WATCHING);
    CHECK_STR(pb(core)->end_title, "Still watching?");
    CHECK_STR(focused_line(core), "Play S1·E5");
    advance_s(env, 60);
    CHECK_INT(fake_player_count(&env->player, "load "), 4);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(loaded_file(env), "/Long Haul/S01E05.mkv start=0 paused");
    /* The Play was input: the count starts again, so E5 prompts as usual. */
    loaded(core, 0);
    play_to(core, DURATION - 5);
    CHECK(pb(core)->prompt);
    test_env_free(env);
}

static void test_any_input_resets_the_still_watching_count(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, HAUL);
    watch_to_the_end(core); /* E1 */
    watch_to_the_end(core); /* E2: 1 */
    loaded(core, 0);        /* E3: 2 */
    press(core, BS_ACTION_UP); /* someone's there */
    play_to(core, DURATION - 1);
    eof(core);
    watch_to_the_end(core); /* E4: 1 */
    loaded(core, 0);        /* E5: 2 */
    play_to(core, DURATION - 5);
    CHECK(pb(core)->prompt);
    test_env_free(env);
}

/* Plays HAUL's E1 at the film rate (the display switches) and E2 Auto-plays,
 * both to their end: "Still watching?" with still_watching_after = 1. */
static void reach_still_watching_at_the_film_rate(test_env *env, bs_core *core)
{
    play_main(core, HAUL);
    loaded_full(core, 0, FILM);
    fake_display_answer(&env->display, core, true);
    advance(env, 5500);
    play_to(core, DURATION - 1);
    eof(core);
    loaded_full(core, 0, FILM);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_STILL_WATCHING);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
}

/* PB-2: an hour on "Still watching?" with nobody there: after 30 min the
 * session ends, the display goes back and the page returns. */
static void test_still_watching_with_nobody_there_ends_the_session_after_30_min(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "still_watching_after = 1");
    reach_still_watching_at_the_film_rate(env, core);
    advance(env, 29 * 60000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_END);
    advance(env, 31 * 60000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_OFF);
    CHECK(!bs_playback_active(bs_core_playback(core)));
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* PB-2: a key at 29 minutes restarts the 30. */
static void test_a_key_on_an_end_screen_restarts_its_30_min(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "still_watching_after = 1");
    reach_still_watching_at_the_film_rate(env, core);
    advance(env, 29 * 60000);
    press(core, BS_ACTION_UP);
    advance(env, 29 * 60000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_END);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    advance(env, 60000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_OFF);
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    test_env_free(env);
}

static void test_still_watching_can_be_set_and_turned_off(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "still_watching_after = 1");
    play_main(core, HAUL);
    watch_to_the_end(core); /* E1 */
    watch_to_the_end(core); /* E2: Auto-play 1 */
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_STILL_WATCHING);
    CHECK_STR(focused_line(core), "Play S1·E3");
    test_env_free(env);

    env = test_env_new();
    core = start(env, "still_watching_after = 0");
    play_main(core, HAUL);
    for (int i = 0; i < 5; i++)
        watch_to_the_end(core);
    CHECK_STR(pb(core)->title, "S1·E6 · Six");
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    test_env_free(env);
}

/* ---- The Next Episode button --------------------------------------------------- */

static void test_the_next_episode_button_jumps_ahead_without_marking_watched(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 0);
    play_to(core, 1200);
    CHECK_STR(focus_last_overlay_button(core), "Next Episode");
    press(core, BS_ACTION_SELECT);
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    CHECK_INT(watched_of(env, EP(5101)), 0);
    CHECK_INT(resume_of(env, EP(5101)), 1200000);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    test_env_free(env);
}

static void test_on_a_seasons_last_episode_the_button_reads_the_next_seasons_first(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E3");
    loaded(core, 0);
    play_to(core, 600);
    CHECK_STR(focus_last_overlay_button(core), "S2·E1");
    press(core, BS_ACTION_SELECT);
    CHECK_STR(loaded_file(env), "/Tall Pines/S02E01.mkv start=0 paused");
    test_env_free(env);
}

static void test_the_next_episode_button_is_hidden_when_the_next_one_cannot_play(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 2", "S2·E4"); /* S2·E5 is missing */
    loaded(core, 0);
    play_to(core, 600);
    CHECK_STR(focus_last_overlay_button(core), "Subtitles");
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    play_row(core, PINES, "Season 2", "S2·E6"); /* S3·E1 is missing */
    loaded(core, 0);
    play_to(core, 600);
    CHECK_STR(focus_last_overlay_button(core), "Subtitles");
    test_env_free(env);
}

/* ---- The display between Episodes ---------------------------------------------- */

static void test_no_display_restore_between_auto_played_episodes_and_one_at_the_end(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded_full(core, 0, FILM);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976");
    fake_display_answer(&env->display, core, true);
    advance(env, 5500);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    /* The next Episode finds the rate matching: no switch, no hold. */
    loaded_full(core, 0, FILM);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    play_to(core, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* HDR output's ticket 03: an HDR Episode turns the Display's HDR on with
 * the rate; the SDR Episode Auto-play goes on to turns it back off (the
 * rate stays), and the end puts the rate back. */
static void test_an_sdr_episode_after_an_hdr_one_turns_hdr_back_off(void)
{
    test_env *env = test_env_new();
    static const char *ranges[sizeof pines_eps / sizeof pines_eps[0]]; /* by index into pines_eps */
    ranges[1] = "HDR10"; /* S1·E1 */
    ranges[2] = "";      /* S1·E2 */
    library[0].fps = 23.976;
    library[0].dynamic_ranges = (const char *const *)ranges;
    bs_core *core = start(env, "hdr_switching = true");
    library[0].fps = 0;
    library[0].dynamic_ranges = NULL;
    env->display.current.hdr = BS_DISPLAY_HDR_OFF;
    env->display.current.hdr_capable = true;
    play_main(core, PINES);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976 hdr on");
    fake_display_answer(&env->display, core, true);
    advance(env, 700);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = DURATION});
    bs_core_on_player_event(core,
                            &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 2160, .fps = FILM, .hdr_offer = true});
    advance(env, 7300);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976 hdr off");
    fake_display_answer(&env->display, core, true);
    CHECK_INT(env->display.current.hdr, BS_DISPLAY_HDR_OFF);
    loaded_full(core, 0, FILM);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_HOLD); /* the TV re-locks for HDR off */
    advance(env, 8000);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

/* Sonarr's mediaInfo.videoFps switches the display while the Episode
 * loads; the next Episode, at the same rate, asks for nothing. */
static void test_sonarrs_frame_rate_switches_early_and_once_across_auto_play(void)
{
    test_env *env = test_env_new();
    library[0].fps = 23.976;
    bs_core *core = start(env, NULL);
    library[0].fps = 0;
    play_main(core, PINES);
    CHECK_STR(fake_display_last(&env->display), "switch 3840x2160@23.976"); /* before the first frame */
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_STARTING);
    fake_display_answer(&env->display, core, true);
    advance(env, 700);
    loaded_full(core, 0, FILM);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_HOLD);
    advance(env, 4800);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    play_to(core, DURATION - 1);
    eof(core);
    loaded_full(core, 0, FILM);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_display_count(&env->display, ""), 1);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_STR(fake_display_last(&env->display), "restore 3840x2160@60");
    test_env_free(env);
}

static void test_the_display_is_restored_when_an_end_screen_returns_to_the_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E3");
    loaded_full(core, 0, FILM);
    fake_display_answer(&env->display, core, true);
    advance(env, 5500);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_SEASON);
    CHECK_INT(fake_display_count(&env->display, "restore"), 0);
    press(core, BS_ACTION_BACK);
    CHECK_INT(fake_display_count(&env->display, "restore"), 1);
    test_env_free(env);
}

/* ---- Focus after playback ------------------------------------------------------- */

static void test_focus_returns_to_the_main_button_which_names_the_next_episode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded(core, 2400);
    play_to(core, 2410);
    press(core, BS_ACTION_BACK); /* dismiss the prompt */
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK_STR(focused_line(core), "Play S1·E2");
    test_env_free(env);
}

static void test_focus_returns_to_the_row_started_from(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E3"); /* not Next Up: the button stays on S1·E1 */
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(focused_section(core), BS_SECTION_EPISODE_LIST);
    CHECK_STR(focused_line(core), "S1·E3");
    test_env_free(env);
}

static void test_focus_moves_to_the_main_button_when_it_moved_on(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E1"); /* the Next Up Episode, from its row */
    loaded(core, 0);
    play_to(core, DURATION - 5);
    eof(core); /* Auto-plays S1·E2 */
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK_STR(focused_line(core), "Play S1·E2");
    test_env_free(env);
}

static void test_after_an_end_screen_focus_is_on_the_next_episode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    /* S1·E1 and E2 Watched first, so S1·E3 is Next Up. */
    CHECK(open_series(core, PINES));
    CHECK(mark_row(core, "Season 1", "S1·E1"));
    CHECK(mark_row(core, "Season 1", "S1·E2"));
    CHECK(focus_row(core, "Season 1", "S1·E3"));
    press(core, BS_ACTION_SELECT);
    loaded(core, 0);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_SEASON);
    press(core, BS_ACTION_BACK);
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK_STR(focused_line(core), "Play S2·E1");
    test_env_free(env);
}

/* ---- The selected Season after playback (ticket 45) ------------------------------ */

static void test_after_the_end_of_season_2_the_page_shows_season_3(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, NULL, 3);
    CHECK(open_series(core, RIDGE));
    CHECK(mark_row(core, "Season 1", "S1·E1"));
    CHECK(mark_row(core, "Season 2", "S2·E1"));
    play_row(core, RIDGE, "Season 2", "S2·E2");
    loaded(core, 0);
    play_to(core, DURATION - 1);
    eof(core);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_SEASON);
    CHECK_STR(pb(core)->end_title, "End of Season 2");
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(main_label(core), "Play S3·E1");
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK_STR(selected_tab(core), "Season 3");
    CHECK_LABELS(page_rows(core), "S3·E1 | S3·E2");
    /* Play's Episode is one Down Down away, as on a fresh page. */
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_line(core), "S3·E1");
    test_env_free(env);
}

static void test_a_playback_return_overrides_a_hand_picked_season(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, NULL, 3);
    CHECK(open_series(core, RIDGE));
    CHECK(select_tab(core, "Season 3"));
    press(core, BS_ACTION_UP);
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    press(core, BS_ACTION_SELECT); /* Play S1·E1 */
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(main_label(core), "Play S1·E1");
    CHECK_STR(selected_tab(core), "Season 1");
    test_env_free(env);
}

static void test_a_hand_picked_season_is_kept_when_nothing_was_played(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, NULL, 3);
    CHECK(open_series(core, RIDGE));
    CHECK(select_tab(core, "Season 3"));
    bs_core_data_changed(core, BS_CHANGE_TITLES); /* what a sync that changed something does */
    CHECK_STR(selected_tab(core), "Season 3");
    press(core, BS_ACTION_UP); /* on the main button, the Season stays too */
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    CHECK_STR(selected_tab(core), "Season 3");
    CHECK_STR(main_label(core), "Play S1·E1");
    test_env_free(env);
}

static void test_a_fresh_series_page_selects_plays_season(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, NULL, 3);
    CHECK(open_series(core, RIDGE));
    CHECK_STR(selected_tab(core), "Season 1");
    CHECK(mark_row(core, "Season 1", "S1·E1"));
    CHECK(mark_row(core, "Season 2", "S2·E1"));
    CHECK(mark_row(core, "Season 2", "S2·E2"));
    CHECK(select_tab(core, "Season 1")); /* picked by hand, then the page closes */
    CHECK(open_series(core, RIDGE));
    CHECK_STR(main_label(core), "Play S3·E1");
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK_STR(selected_tab(core), "Season 3");
    test_env_free(env);
}

/* A Menu mark isn't playback: focus stays where it was. */
static void test_a_menu_mark_does_not_move_focus_to_the_main_button(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E3");
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK(mark_row(core, "Season 1", "S1·E1"));
    CHECK_INT(focused_section(core), BS_SECTION_EPISODE_LIST);
    CHECK_STR(focused_line(core), "S1·E1");
    test_env_free(env);
}

/* ---- Tracks (ticket 13) across Episodes ---------------------------------------- */

static const bs_player_track two_audio[] = {
    {.id = 1, .audio = true, .lang = "eng", .codec = "ac3", .channels = 6, .is_default = true},
    {.id = 2, .audio = true, .lang = "jpn", .codec = "ac3", .channels = 6},
};

static void loaded_with_tracks(bs_core *core, double credits_at)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TRACK_LIST, .tracks = two_audio,
                                                     .track_count = 2});
    loaded(core, credits_at);
}

static bool picker_open(bs_core *core)
{
    return model(core)->overlay.active && model(core)->overlay.kind == BS_SCREEN_track_picker;
}

static void test_an_audio_choice_on_one_episode_carries_to_the_next(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded_with_tracks(core, 0);
    play_to(core, 60);
    press(core, BS_ACTION_DOWN); /* the overlay's buttons: Audio is the second */
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT);
    CHECK(picker_open(core));
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN); /* under Auto and English */
    press(core, BS_ACTION_SELECT); /* More languages… */
    press(core, BS_ACTION_SELECT); /* Japanese */
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK(!picker_open(core));
    play_to(core, DURATION - 1);
    eof(core); /* Auto-plays S1·E2 */
    CHECK_STR(loaded_file(env), "/Tall Pines/S01E02.mkv start=0 paused");
    bs_ptr_list_clear(&env->player.commands, free);
    loaded_with_tracks(core, 0);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2"); /* remembered for the Series */
    test_env_free(env);
}

static void test_a_picker_left_open_closes_when_auto_play_moves_on(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded_with_tracks(core, DURATION - 20);
    play_to(core, DURATION - 20);
    CHECK(pb(core)->prompt);
    press(core, BS_ACTION_MENU);
    CHECK(picker_open(core));
    advance_s(env, 10); /* the countdown runs out under it */
    CHECK(!picker_open(core));
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_STR(pb(core)->title, "S1·E2 · Second Growth");
    test_env_free(env);

    env = test_env_new();
    core = start(env, NULL);
    play_row(core, PINES, "Season 1", "S1·E3");
    loaded_with_tracks(core, 0);
    play_to(core, DURATION - 1);
    press(core, BS_ACTION_MENU);
    eof(core);
    CHECK(!picker_open(core));
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(pb(core)->end, BS_PLAYBACK_END_SEASON);
    CHECK_STR(focused_line(core), "Play S2·E1");
    test_env_free(env);
}

/* Ticket 50: a subtitle pick is remembered for the Series and carries to
 * the next Episode; Auto forgets it for the whole Series. */
static const bs_player_track series_tracks[] = {
    {.id = 1, .audio = true, .lang = "eng", .codec = "ac3", .channels = 6, .is_default = true},
    {.id = 2, .audio = true, .lang = "jpn", .codec = "ac3", .channels = 6},
    {.id = 1, .lang = "eng", .codec = "subrip"},
    {.id = 2, .lang = "spa", .codec = "subrip"},
};

static void loaded_with_subtitles(bs_core *core)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TRACK_LIST, .tracks = series_tracks,
                                                     .track_count = 4});
    loaded(core, 0);
}

static void open_subtitles_picker(bs_core *core)
{
    if (!pb(core)->overlay)
        press(core, BS_ACTION_DOWN);
    for (int i = 0; i < 3; i++)
        press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_RIGHT); /* Subtitles is the third button */
    press(core, BS_ACTION_SELECT);
    CHECK(picker_open(core));
}

static const char *picker_line(bs_core *core, int i)
{
    const bs_model_section *s = &model(core)->overlay.sections[0];
    return i < (int)s->item_count ? s->items[i].lines[0] : "";
}

static void test_a_subtitle_pick_carries_across_the_series_and_auto_resets_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_main(core, PINES);
    loaded_with_subtitles(core);
    play_to(core, 60);
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no"); /* English audio: off by the rule */
    open_subtitles_picker(core);
    CHECK_STR(picker_line(core, 0), "Auto (Off)");
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT); /* English */
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 1");
    CHECK_INT(state_int(env, "SELECT count(*) FROM track_choice WHERE key = ?1 AND sub_lang = 'en'", PINES), 1);
    CHECK_INT(state_int(env, "SELECT count(*) FROM track_choice WHERE key = ?1", EP(5101)), 0); /* not per Episode */

    play_to(core, DURATION - 1);
    eof(core); /* Auto-plays S1·E2 */
    CHECK_STR(pb(core)->title, "S1·E2 · Second Growth");
    bs_ptr_list_clear(&env->player.commands, free);
    loaded_with_subtitles(core);
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 1"); /* the Series' pick */
    open_subtitles_picker(core);
    const bs_model_section *sec = &model(core)->overlay.sections[0];
    CHECK(sec->item_count > 2 && sec->items[2].selected && sec->items[2].badge != NULL);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_SELECT); /* Auto */
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no");
    CHECK_INT(state_int(env, "SELECT count(*) FROM track_choice WHERE key = ?1", PINES), 0);

    /* Another Episode of the Series, started by hand: Auto there too. */
    press(core, BS_ACTION_BACK); /* the overlay hides */
    press(core, BS_ACTION_BACK); /* "Stop watching?" */
    ANSWER_STOP(core);           /* stops */
    play_row(core, PINES, "Season 2", "S2·E1");
    bs_ptr_list_clear(&env->player.commands, free);
    loaded_with_subtitles(core);
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no");
    test_env_free(env);
}

/* Coverage pass (2026-11-12), ticket 45: a plain refresh (a mark through
 * the main button's Menu) moves the Season to Play's new target when
 * nothing was picked by hand and focus isn't on a row; with focus on a
 * row the Season stays. */
static void test_a_mark_on_the_main_button_moves_the_season_to_plays(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with(env, NULL, 3);
    CHECK(open_series(core, RIDGE));
    CHECK_STR(main_label(core), "Play S1·E1");
    CHECK_STR(selected_tab(core), "Season 1");
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK(menu_choose(core, "Mark watched")); /* S1·E1: Play moves to S2·E1 */
    CHECK_STR(main_label(core), "Play S2·E1");
    CHECK_STR(selected_tab(core), "Season 2");
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    /* Focus on a row: a mark there leaves the Season where it is. */
    CHECK(mark_row(core, "Season 2", "S2·E1"));
    CHECK(mark_row(core, "Season 2", "S2·E2")); /* Play moves to S3·E1 */
    CHECK_STR(main_label(core), "Play S3·E1");
    CHECK_STR(selected_tab(core), "Season 2");
    CHECK_INT(focused_section(core), BS_SECTION_EPISODE_LIST);
    test_env_free(env);
}

/* ---- An Episode key moving during a pause (Codex KD-02) ------------------------- */

/* Quiet Harbour (tvdb 800): no Episode has a tvdbId yet, so each is keyed
 * by Season and number. S1·E1 file, S1·E2–E3 one file, S1·E4 file. */
static fake_episode harbour_eps[] = {
    {1, 1, 0, "Fog", "2025-02-01T02:00:00Z", 801, NULL, 45},
    {1, 2, 0, "Tide I", "2025-02-08T02:00:00Z", 802, NULL, 45},
    {1, 3, 0, "Tide II", "2025-02-08T02:00:00Z", 802, NULL, 45},
    {1, 4, 0, "Lamp", "2025-02-15T02:00:00Z", 804, NULL, 45},
};
static fake_series harbour[] = {{.id = 8, .tvdb = 800, .title = "Quiet Harbour", .year = 2025,
                                 .episodes = harbour_eps, .episode_count = 4}};
#define HARBOUR "tvdb:800"
#define SONARR_HISTORY "http://sonarr.test:8989/api/v3/history/since"

/* Quiet Harbour alone, with a quick check every minute. */
static bs_core *start_harbour(test_env *env)
{
    for (size_t i = 0; i < 4; i++)
        harbour_eps[i].tvdb = 0;
    harbour[0].stats = NULL;
    char *toml = bs_xasprintf("quick_check_interval = \"1m\"\n%s[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n",
                              test_minimal_config, env->share_dir);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    /* Every Episode's name, as start_with: the shared file may be named
     * after either of its Episodes. */
    for (size_t i = 0; i < 4; i++) {
        char *rel = bs_xasprintf("share/Quiet Harbour/S01E%02d.mkv", harbour_eps[i].number);
        test_env_write(env, rel, "not really a video", 0644);
        free(rel);
    }
    fake_http_respond(&env->http, SONARR_HISTORY "*", 200, "[]");
    return start_with_series(env, harbour, 1);
}

/* While paused: Sonarr learns every tvdbId, and the next quick check's
 * light sync (a pause doesn't hold it) moves state.db to the new keys. */
static void tvdb_ids_arrive_during_the_pause(test_env *env)
{
    for (size_t i = 0; i < 4; i++)
        harbour_eps[i].tvdb = 8101 + (long long)i;
    harbour[0].stats = "tvdb ids";
    fake_sonarr_serve(&env->http, harbour, 1);
    char date[32], answer[96];
    bs_format_iso8601(env->clock.wall_ms + 30000, date, sizeof date);
    snprintf(answer, sizeof answer, "[{\"eventType\":\"downloadFolderImported\",\"date\":\"%s\"}]", date);
    fake_http_respond(&env->http, SONARR_HISTORY "*", 200, answer);
    size_t fetched = fake_http_calls_to(&env->http, "http://sonarr.test:8989/api/v3/episode");
    advance_s(env, 60);
    bs_core_tick(env->core);
    CHECK_INT(fake_http_calls_to(&env->http, "http://sonarr.test:8989/api/v3/episode"), fetched + 1);
    fake_http_respond(&env->http, SONARR_HISTORY "*", 200, "[]");
}

static void test_a_key_moving_during_a_pause_takes_the_rest_of_the_session_along(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_harbour(env);
    play_main(core, HARBOUR);
    CHECK_STR(pb(core)->subject.key, "tvdb:800:s01e01");
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    CHECK_INT(resume_of(env, "tvdb:800:s01e01"), 600000);
    tvdb_ids_arrive_during_the_pause(env);
    CHECK_INT(resume_of(env, "tvdb:800:ep:8101"), 600000);
    CHECK_INT(resume_of(env, "tvdb:800:s01e01"), NO_ROW);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PAUSED);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(pb(core)->phase, BS_PLAYBACK_PLAYING);
    play_to(core, 900);
    advance_s(env, 10); /* a periodic save */
    CHECK_INT(resume_of(env, "tvdb:800:ep:8101"), 900000);
    CHECK_INT(watched_of(env, "tvdb:800:s01e01"), NO_ROW);
    play_to(core, DURATION - 8); /* Watched; the Next Episode prompt */
    CHECK_INT(watched_of(env, "tvdb:800:ep:8101"), 1);
    CHECK_INT(watched_of(env, "tvdb:800:s01e01"), NO_ROW);
    CHECK(pb(core)->prompt);
    eof(core); /* Auto-play: the next Episode under its new key */
    CHECK_INT(fake_player_count(&env->player, "load "), 2); /* S1·E2–E3's file */
    CHECK_STR(pb(core)->subject.key, "tvdb:800:ep:8102");
    CHECK_STR(pb(core)->title, "S1·E2–E3 · Tide I");
    test_env_free(env);
}

static void test_a_key_moving_during_a_pause_takes_every_episode_of_the_file_along(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_harbour(env);
    play_row(core, HARBOUR, "Season 1", "S1·E2–E3");
    loaded(core, 0);
    play_to(core, 600);
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK_INT(resume_of(env, "tvdb:800:s01e03"), 600000);
    tvdb_ids_arrive_during_the_pause(env);
    press(core, BS_ACTION_PLAY_PAUSE);
    play_to(core, 900);
    advance_s(env, 10);
    CHECK_INT(resume_of(env, "tvdb:800:ep:8102"), 900000);
    CHECK_INT(resume_of(env, "tvdb:800:ep:8103"), 900000);
    play_to(core, 2500);
    eof(core);
    CHECK_INT(watched_of(env, "tvdb:800:ep:8102"), 1);
    CHECK_INT(watched_of(env, "tvdb:800:ep:8103"), 1);
    CHECK_INT(watched_of(env, "tvdb:800:s01e02"), NO_ROW);
    CHECK_INT(watched_of(env, "tvdb:800:s01e03"), NO_ROW);
    test_env_free(env);
}

int main(void)
{
    RUN(test_a_key_moving_during_a_pause_takes_the_rest_of_the_session_along);
    RUN(test_a_key_moving_during_a_pause_takes_every_episode_of_the_file_along);
    RUN(test_an_audio_choice_on_one_episode_carries_to_the_next);
    RUN(test_a_picker_left_open_closes_when_auto_play_moves_on);
    RUN(test_a_subtitle_pick_carries_across_the_series_and_auto_resets_it);
    RUN(test_an_episode_plays_through_path_mapping_with_its_heading);
    RUN(test_an_episode_resumes_and_marks_watched_at_the_threshold);
    RUN(test_a_multi_episode_file_plays_once_and_tracks_every_episode);
    RUN(test_a_multi_episode_save_is_all_or_nothing);
    RUN(test_a_multi_episode_mark_is_all_or_nothing_and_waits_for_the_next_save);
    RUN(test_an_early_end_of_file_never_marks_watched_or_auto_plays);
    RUN(test_a_seek_past_the_threshold_and_back_keeps_the_resume_point);
    RUN(test_the_prompt_comes_at_the_credits_chapter_and_counts_down_to_auto_play);
    RUN(test_without_a_credits_chapter_the_prompt_takes_the_last_15_s_to_the_end);
    RUN(test_a_2642_s_episode_without_chapters_plays_to_its_end);
    RUN(test_a_short_file_without_chapters_prompts_from_its_half);
    RUN(test_a_credits_chapter_still_auto_plays_after_10_s_before_the_end);
    RUN(test_seeking_back_hides_the_prompt_in_both_modes);
    RUN(test_without_a_credits_chapter_back_and_pause_behave_as_with_one);
    RUN(test_the_credits_fallback_comes_from_the_config);
    RUN(test_ok_on_the_prompt_plays_the_next_episode_now);
    RUN(test_back_dismisses_the_prompt_and_the_file_ends_to_the_series_page);
    RUN(test_the_countdown_holds_while_paused);
    RUN(test_the_countdown_holds_while_stop_watching_is_up);
    RUN(test_the_end_of_the_file_during_the_countdown_auto_plays_at_once);
    RUN(test_after_a_multi_episode_file_auto_play_continues_after_its_last_episode);
    RUN(test_an_auto_played_episode_resumes_from_its_resume_point);
    RUN(test_a_season_boundary_offers_the_next_season_without_crossing);
    RUN(test_back_on_the_end_of_season_screen_returns_to_the_series_page);
    RUN(test_with_no_playable_next_season_the_end_returns_to_the_series_page);
    RUN(test_a_missing_next_episode_ends_on_the_missing_screen);
    RUN(test_specials_never_auto_play);
    RUN(test_auto_play_off_turns_it_all_off);
    RUN(test_still_watching_after_three_auto_plays_with_no_input);
    RUN(test_any_input_resets_the_still_watching_count);
    RUN(test_still_watching_can_be_set_and_turned_off);
    RUN(test_still_watching_with_nobody_there_ends_the_session_after_30_min);
    RUN(test_a_key_on_an_end_screen_restarts_its_30_min);
    RUN(test_the_next_episode_button_jumps_ahead_without_marking_watched);
    RUN(test_on_a_seasons_last_episode_the_button_reads_the_next_seasons_first);
    RUN(test_the_next_episode_button_is_hidden_when_the_next_one_cannot_play);
    RUN(test_no_display_restore_between_auto_played_episodes_and_one_at_the_end);
    RUN(test_sonarrs_frame_rate_switches_early_and_once_across_auto_play);
    RUN(test_an_sdr_episode_after_an_hdr_one_turns_hdr_back_off);
    RUN(test_the_display_is_restored_when_an_end_screen_returns_to_the_page);
    RUN(test_focus_returns_to_the_main_button_which_names_the_next_episode);
    RUN(test_focus_returns_to_the_row_started_from);
    RUN(test_focus_moves_to_the_main_button_when_it_moved_on);
    RUN(test_after_an_end_screen_focus_is_on_the_next_episode);
    RUN(test_a_menu_mark_does_not_move_focus_to_the_main_button);
    RUN(test_after_the_end_of_season_2_the_page_shows_season_3);
    RUN(test_a_playback_return_overrides_a_hand_picked_season);
    RUN(test_a_hand_picked_season_is_kept_when_nothing_was_played);
    RUN(test_a_fresh_series_page_selects_plays_season);
    RUN(test_a_mark_on_the_main_button_moves_the_season_to_plays);
    return test_report();
}
