/* Track selection and pickers (ticket 13), through the Playback Controller:
 * the choice made from the Player's track list before the unpause (in
 * either order of list and first frame), the Audio and Subtitles buttons
 * and Menu opening the picker, its contents and labels, a pick being
 * applied and remembered per Movie in state.db as language + kind, and the
 * remembered choice winning on the next play. Tickets 50 and 53: "Auto"
 * first in each picker, only explicit picks remembered (audio and
 * subtitles apart), Auto forgetting a pick, Auto subtitles following an
 * audio change (The Empire Strikes Back's sequence), the chosen mark, and
 * state.db migration 7 on a store from before. Actions and scripted Player
 * events in; the Player's commands, the Screen Model and state.db out.
 * (Series-keyed memory is in test_autoplay.c.) */
#include <sqlite3.h>
#include <stdlib.h>

#include "../test.h"
#include "core/store/db.h"
#include "harness.h"

/* ---- Driving it ------------------------------------------------------------ */

static void load_config(test_env *env, const char *playback_table)
{
    char *toml = bs_xasprintf("%s%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config,
                              playback_table ? playback_table : "", env->share_dir);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
}

static bs_core *start(test_env *env, const char *playback_table)
{
    load_config(env, playback_table);
    test_env_write(env, "share/m01.mkv", "not really a video", 0644);
    test_env_write(env, "share/m02.mkv", "not really a video", 0644);
    fake_movie movies[] = {
        {.tmdb = 1001, .title = "Movie 01", .year = 2000, .file = "/movies/m01.mkv", .date_added = "2026-01-01T00:00:00Z"},
        {.tmdb = 1002, .title = "Movie 02", .year = 2000, .file = "/movies/m02.mkv", .date_added = "2026-01-01T00:00:00Z"},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static void tap(bs_core *core, bs_action action)
{
    bs_core_on_action(core, &(bs_action_event){.action = action, .phase = BS_ACTION_PRESS});
    bs_core_on_action(core, &(bs_action_event){.action = action, .phase = BS_ACTION_RELEASE});
}

static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }

static void event(bs_core *core, bs_player_event_kind kind, double number)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = kind, .number = number});
}

static void send_tracks(bs_core *core, const bs_player_track *tracks, size_t count)
{
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TRACK_LIST, .tracks = tracks, .track_count = count});
}

/* A film with English 5.1 (default), Japanese, and English commentary audio, and
 * English full / SDH / forced, Spanish and und subtitles. */
static const bs_player_track *film_tracks(size_t *count)
{
    static const bs_player_track tracks[] = {
        {.id = 1, .audio = true, .lang = "eng", .codec = "truehd", .codec_profile = "Dolby TrueHD + Dolby Atmos",
         .channels = 8, .is_default = true},
        {.id = 2, .audio = true, .lang = "jpn", .codec = "ac3", .channels = 6},
        {.id = 3, .audio = true, .lang = "eng", .title = "Director's Commentary", .codec = "aac", .channels = 2},
        {.id = 4, .lang = "eng", .title = "Forced", .forced = true, .codec = "hdmv_pgs_subtitle"},
        {.id = 5, .lang = "eng", .codec = "hdmv_pgs_subtitle"},
        {.id = 6, .lang = "eng", .title = "SDH", .hearing_impaired = true, .codec = "hdmv_pgs_subtitle"},
        {.id = 7, .lang = "spa", .codec = "hdmv_pgs_subtitle"},
        {.id = 8, .lang = "und", .codec = "hdmv_pgs_subtitle"},
    };
    *count = sizeof tracks / sizeof tracks[0];
    return tracks;
}

/* From the grid: the first Movie's page, Play, then the Player's events:
 * the track list and then the first frame (list_first), or the other way. */
static void play_with(test_env *env, const bs_player_track *tracks, size_t count, bool list_first)
{
    tap(env->core, BS_ACTION_SELECT);
    tap(env->core, BS_ACTION_SELECT);
    event(env->core, BS_PLAYER_DURATION, 7200);
    if (list_first)
        send_tracks(env->core, tracks, count);
    event(env->core, BS_PLAYER_LOADED, 1080);
    if (!list_first)
        send_tracks(env->core, tracks, count);
    event(env->core, BS_PLAYER_TIME_POS, 1);
}

static void play_film(test_env *env)
{
    size_t n;
    const bs_player_track *t = film_tracks(&n);
    play_with(env, t, n, true);
}

static size_t index_of(test_env *env, const char *prefix)
{
    for (size_t i = 0; i < env->player.commands.count; i++)
        if (strncmp(env->player.commands.items[i], prefix, strlen(prefix)) == 0)
            return i;
    return (size_t)-1;
}

static void forget_commands(test_env *env) { bs_ptr_list_clear(&env->player.commands, free); }

/* Back (the overlay first hides) asks "Stop watching?" (ticket 68), and
 * Stop there returns to the Movie page. */
static void stop(test_env *env)
{
    for (int i = 0; i < 3 && bs_model_top(bs_core_model(env->core))->kind == BS_SCREEN_playback; i++) {
        tap(env->core, BS_ACTION_BACK);
        test_answer_stop(env->core);
    }
    forget_commands(env);
}

/* ---- state.db ------------------------------------------------------------------- */

/* The remembered choice as "audio|sub_lang|sub_kind" ("-" for NULL), or NULL without a row. */
static char *remembered(test_env *env, const char *key)
{
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL);
    free(path);
    char *out = NULL;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT audio_lang, sub_lang, sub_kind FROM track_choice WHERE key = ?1", -1, &st,
                           NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *c0 = (const char *)sqlite3_column_text(st, 0);
            const char *c1 = (const char *)sqlite3_column_text(st, 1);
            const char *c2 = (const char *)sqlite3_column_text(st, 2);
            out = bs_xasprintf("%s|%s|%s", c0 ? c0 : "-", c1 ? c1 : "-", c2 ? c2 : "-");
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

/* ---- Pickers -------------------------------------------------------------------- */

static const bs_model_overlay *overlay(bs_core *core) { return &model(core)->overlay; }

static bool picker_open(bs_core *core)
{
    return overlay(core)->active && overlay(core)->kind == BS_SCREEN_track_picker;
}

/* The overlay's labels, "a|b|c", of section `s`. */
static char *labels(bs_core *core, size_t s)
{
    char *out = bs_xstrdup("");
    const bs_model_section *sec = &overlay(core)->sections[s];
    for (size_t i = 0; i < sec->item_count; i++) {
        char *next = bs_xasprintf("%s%s%s%s%s", out, i ? "|" : "", sec->items[i].selected ? "*" : "",
                                  sec->items[i].lines[0], sec->items[i].badge ? " [Chosen]" : "");
        free(out);
        out = next;
    }
    return out;
}

static void press_button(bs_core *core, int index)
{
    if (!model(core)->playback.overlay)
        tap(core, BS_ACTION_DOWN); /* the overlay, on the buttons */
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_LEFT); /* back to the first (a picker closed leaves focus on its button) */
    for (int i = 0; i < index; i++)
        tap(core, BS_ACTION_RIGHT);
    tap(core, BS_ACTION_SELECT);
}

/* ---- Choosing before the unpause ----------------------------------------------------- */

static void test_the_default_tracks_are_set_before_the_unpause(void)
{
    test_env *env = test_env_new();
    start(env, NULL);
    size_t n;
    const bs_player_track *t = film_tracks(&n);
    play_with(env, t, n, true);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 1");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 4"); /* English audio: only the forced track */
    CHECK(index_of(env, "aid") < index_of(env, "pause no"));
    CHECK(index_of(env, "sid") < index_of(env, "pause no"));
    test_env_free(env);
}

static void test_forced_subtitles_come_on_for_household_audio(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    (void)core;
    static const bs_player_track t[] = {
        {.id = 1, .audio = true, .lang = "eng", .codec = "ac3", .channels = 6},
        {.id = 2, .lang = "eng", .codec = "subrip"},
        {.id = 3, .lang = "eng", .title = "Foreign Parts Only", .codec = "subrip"},
    };
    play_with(env, t, 3, true);
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 3");
    test_env_free(env);
}

static void test_foreign_audio_turns_on_full_subtitles(void)
{
    test_env *env = test_env_new();
    start(env, "[playback]\naudio_languages = [\"ja\"]\n");
    size_t n;
    const bs_player_track *t = film_tracks(&n);
    play_with(env, t, n, true);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 5"); /* full over SDH and forced */
    test_env_free(env);
}

static void test_a_list_after_the_first_frame_is_applied_when_it_arrives(void)
{
    test_env *env = test_env_new();
    start(env, "[playback]\naudio_languages = [\"ja\"]\n");
    size_t n;
    const bs_player_track *t = film_tracks(&n);
    play_with(env, t, n, false);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 5");
    /* A changed list later (an external subtitle found) isn't a new choice. */
    size_t before = env->player.commands.count;
    send_tracks(env->core, t, n);
    CHECK_INT(env->player.commands.count, before);
    test_env_free(env);
}

static void test_a_file_without_audio_tracks_leaves_the_players_choice(void)
{
    test_env *env = test_env_new();
    start(env, NULL);
    static const bs_player_track t[] = {{.id = 1, .audio = true, .title = "Commentary", .lang = "eng", .codec = "aac"}};
    play_with(env, t, 1, true);
    CHECK_INT(fake_player_count(&env->player, "aid"), 0);
    test_env_free(env);
}

/* ---- Opening the pickers --------------------------------------------------------------- */

static void test_the_audio_button_opens_the_audio_picker(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 1);
    CHECK(picker_open(core));
    CHECK_STR(overlay(core)->title, "Audio");
    CHECK_INT(overlay(core)->section_count, 1);
    char *l = labels(core, 0);
    /* Preferred (English), the playing track stays; Japanese is under More languages…. */
    CHECK_STR(l, "*Auto (English · TrueHD Atmos 7.1)|English · TrueHD Atmos 7.1|English · Commentary · AAC Stereo|"
                 "More languages…");
    free(l);
    test_env_free(env);
}

static void test_the_subtitles_button_opens_the_subtitle_picker(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 2);
    CHECK(picker_open(core));
    CHECK_STR(overlay(core)->title, "Subtitles");
    char *l = labels(core, 0);
    CHECK_STR(l, "*Auto (English forced)|Off|English (forced)|English|English (SDH)|Unknown 1|More languages…");
    free(l);
    test_env_free(env);
}

static void test_menu_opens_one_picker_with_both_sections(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    tap(core, BS_ACTION_MENU);
    CHECK(picker_open(core));
    CHECK_INT(overlay(core)->section_count, 2);
    CHECK_STR(overlay(core)->sections[0].title, "Audio");
    CHECK_STR(overlay(core)->sections[1].title, "Subtitles");
    /* Focus starts on what is selected in the first section (Auto); Down crosses into the next. */
    CHECK_INT(overlay(core)->focus.section, 0);
    CHECK_INT(overlay(core)->focus.item, 0);
    for (int i = 0; i < 4; i++)
        tap(core, BS_ACTION_DOWN);
    CHECK_INT(overlay(core)->focus.section, 1);
    CHECK_INT(overlay(core)->focus.item, 0);
    tap(core, BS_ACTION_UP);
    CHECK_INT(overlay(core)->focus.section, 0);
    tap(core, BS_ACTION_MENU); /* Menu again closes it */
    CHECK(!picker_open(core));
    test_env_free(env);
}

static void test_more_languages_expands_in_place(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 1);
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_DOWN); /* More languages… */
    tap(core, BS_ACTION_SELECT);
    CHECK(picker_open(core)); /* still open */
    char *l = labels(core, 0);
    CHECK_STR(l, "*Auto (English · TrueHD Atmos 7.1)|English · TrueHD Atmos 7.1|English · Commentary · AAC Stereo|"
                 "Japanese · Dolby Digital 5.1");
    free(l);
    CHECK_INT(overlay(core)->focus.item, 3); /* on the first language it revealed */
    test_env_free(env);
}

static void test_back_closes_the_picker_without_a_change(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    forget_commands(env);
    press_button(core, 2);
    tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_BACK);
    CHECK(!picker_open(core));
    CHECK_INT(env->player.commands.count, 0);
    char *r = remembered(env, "tmdb:1001");
    CHECK(r == NULL);
    free(r);
    /* Playback is still running beneath: Back (overlay hides first) then stops. */
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    test_env_free(env);
}

static void test_the_picker_closes_when_the_file_ends(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    tap(core, BS_ACTION_MENU);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = BS_PLAYER_END_EOF});
    CHECK(!picker_open(core));
    CHECK(bs_model_top(model(core))->kind != BS_SCREEN_playback);
    test_env_free(env);
}

/* ---- Picking and remembering ------------------------------------------------------------ */

static void test_picking_a_subtitle_track_plays_and_remembers_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 2);
    /* Focus starts on Auto, which plays the forced track now. */
    for (int i = 0; i < 4; i++)
        tap(core, BS_ACTION_DOWN); /* Off, English (forced), English, English (SDH) */
    tap(core, BS_ACTION_SELECT);
    CHECK(!picker_open(core));
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 6");
    char *r = remembered(env, "tmdb:1001");
    CHECK_STR(r, "-|en|sdh");
    free(r);
    char *other = remembered(env, "tmdb:1002");
    CHECK(other == NULL); /* the other Movie is untouched */
    free(other);
    test_env_free(env);
}

static void test_picking_an_audio_track_plays_and_remembers_its_language(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 1);
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_SELECT); /* More languages… */
    tap(core, BS_ACTION_SELECT); /* Japanese */
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    char *r = remembered(env, "tmdb:1001");
    CHECK_STR(r, "ja|-|-");
    free(r);
    test_env_free(env);
}

static void test_a_commentary_pick_is_for_this_time_only(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 1);
    tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_DOWN); /* the commentary */
    tap(core, BS_ACTION_SELECT);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 3");
    char *r = remembered(env, "tmdb:1001");
    CHECK(r == NULL);
    free(r);
    test_env_free(env);
}

static void test_a_remembered_choice_wins_on_the_next_play(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    size_t n;
    const bs_player_track *t = film_tracks(&n);
    play_with(env, t, n, true);
    press_button(core, 1);
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_SELECT);
    tap(core, BS_ACTION_SELECT); /* Japanese audio */
    stop(env);

    /* Playing it again: the table alone would choose English audio. */
    play_with(env, t, n, true);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    test_env_free(env);
}

static void test_remembered_off_wins_over_foreign_audio_subtitles(void)
{
    test_env *env = test_env_new();
    start(env, "[playback]\naudio_languages = [\"ja\"]\n");
    size_t n;
    const bs_player_track *t = film_tracks(&n);
    play_with(env, t, n, true);
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 5"); /* Japanese audio: English subtitles */
    press_button(env->core, 2);
    tap(env->core, BS_ACTION_DOWN); /* focus starts on Auto; Off is under it */
    tap(env->core, BS_ACTION_SELECT); /* Off */
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no");
    char *r = remembered(env, "tmdb:1001");
    CHECK_STR(r, "-||off");
    free(r);
    stop(env);
    play_with(env, t, n, true);
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no");
    test_env_free(env);
}

/* ---- Auto and explicit picks (tickets 50, 53) -------------------------------------------- */

static char log_buf[8192];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self;
    (void)level;
    (void)module;
    size_t used = strlen(log_buf);
    snprintf(log_buf + used, sizeof log_buf - used, "%s\n", message);
}

/* The Empire Strikes Back as ticket 53 found it: Italian audio flagged
 * default, English second; full English and Italian subtitles. */
static const bs_player_track empire[] = {
    {.id = 1, .audio = true, .lang = "ita", .codec = "dts", .channels = 6, .is_default = true},
    {.id = 2, .audio = true, .lang = "eng", .codec = "dts", .channels = 6},
    {.id = 11, .lang = "eng", .codec = "subrip"},
    {.id = 12, .lang = "ita", .codec = "subrip"},
};
#define EMPIRE_N (sizeof empire / sizeof empire[0])

/* Ticket 53: Italian plays with the automatic full English subtitles; the
 * Household picks English audio. The subtitles turn off by the rule and
 * nothing about them is remembered, then or on the next play. */
static void test_the_empire_sequence_remembers_only_the_audio(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, "[playback]\naudio_languages = [\"it\"]\n");
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    play_with(env, empire, EMPIRE_N, true);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 1");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 11");
    CHECK_CONTAINS(log_buf, "tracks of tmdb:1001: audio #1 Italian (rule: audio_languages), "
                            "subtitles #11 English (rule: audio is Italian)");
    press_button(core, 1);
    char *l = labels(core, 0);
    CHECK_STR(l, "*Auto (Italian · DTS 5.1)|Italian · DTS 5.1|More languages…");
    free(l);
    tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_SELECT); /* More languages… */
    tap(core, BS_ACTION_SELECT); /* English */
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no"); /* English audio: the rule turns them off */
    char *r = remembered(env, "tmdb:1001");
    CHECK_STR(r, "en|-|-"); /* the subtitles were automatic: not stored */
    free(r);
    press_button(core, 2);
    l = labels(core, 0);
    CHECK_STR(l, "*Auto (Off)|Off|English|More languages…");
    free(l);
    tap(core, BS_ACTION_BACK);
    stop(env);

    log_buf[0] = 0;
    play_with(env, empire, EMPIRE_N, true);
    bs_log_set_sink(NULL, NULL);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no");
    CHECK_CONTAINS(log_buf, "tracks of tmdb:1001: audio #2 English (remembered), subtitles off (rule: audio is English)");
    test_env_free(env);
}

/* Ticket 49 with the default config: no audio_languages, so English (the
 * Household's) wins over the flagged Italian, and the subtitles stay off. */
static void test_the_empire_with_the_default_config_plays_english(void)
{
    test_env *env = test_env_new();
    start(env, NULL);
    play_with(env, empire, EMPIRE_N, true);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid no");
    test_env_free(env);
}

static void test_auto_forgets_the_subtitle_pick(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 2);
    for (int i = 0; i < 4; i++)
        tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_SELECT); /* English (SDH) */
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 6");
    press_button(core, 2);
    char *l = labels(core, 0);
    CHECK_STR(l, "Auto (English forced)|Off|English (forced)|English|*English (SDH) [Chosen]|Unknown 1|More languages…");
    free(l);
    CHECK_INT(overlay(core)->focus.item, 4); /* on the pick */
    for (int i = 0; i < 4; i++)
        tap(core, BS_ACTION_UP);
    tap(core, BS_ACTION_SELECT); /* Auto */
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 4"); /* the rule: forced */
    char *r = remembered(env, "tmdb:1001");
    CHECK(r == NULL); /* nothing left: the row is gone */
    free(r);
    press_button(core, 2);
    l = labels(core, 0);
    CHECK_STR(l, "*Auto (English forced)|Off|English (forced)|English|English (SDH)|Unknown 1|More languages…");
    free(l);
    test_env_free(env);
}

static void test_auto_forgets_the_audio_pick_and_the_subtitles_follow(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 1);
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_SELECT);
    tap(core, BS_ACTION_SELECT); /* Japanese */
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 5"); /* Auto subtitles: Japanese audio, full English */
    char *r = remembered(env, "tmdb:1001");
    CHECK_STR(r, "ja|-|-");
    free(r);
    press_button(core, 1);
    char *l = labels(core, 0);
    CHECK_STR(l, "Auto (English · TrueHD Atmos 7.1)|English · TrueHD Atmos 7.1|English · Commentary · AAC Stereo|"
                 "*Japanese · Dolby Digital 5.1 [Chosen]");
    free(l);
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_UP);
    tap(core, BS_ACTION_SELECT); /* Auto */
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 1");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 4"); /* back to English audio: only the forced */
    r = remembered(env, "tmdb:1001");
    CHECK(r == NULL);
    free(r);
    stop(env);
    play_film(env);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 1");
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 4");
    test_env_free(env);
}

/* A subtitle pick holds through audio changes, and Auto on the audio
 * leaves it. */
static void test_a_subtitle_pick_does_not_follow_the_audio(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 2);
    tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_SELECT); /* Off */
    press_button(core, 1);
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_DOWN);
    forget_commands(env);
    tap(core, BS_ACTION_SELECT);
    tap(core, BS_ACTION_SELECT); /* Japanese */
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 2");
    CHECK_INT(fake_player_count(&env->player, "sid"), 0); /* still off */
    char *r = remembered(env, "tmdb:1001");
    CHECK_STR(r, "ja||off");
    free(r);
    press_button(core, 1);
    for (int i = 0; i < 3; i++)
        tap(core, BS_ACTION_UP);
    tap(core, BS_ACTION_SELECT); /* Auto audio */
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 1");
    CHECK_INT(fake_player_count(&env->player, "sid"), 0);
    r = remembered(env, "tmdb:1001");
    CHECK_STR(r, "-||off");
    free(r);
    press_button(core, 2);
    char *l = labels(core, 0);
    CHECK_STR(l, "Auto (English forced)|*Off [Chosen]|English (forced)|English|English (SDH)|Unknown 1|"
                 "More languages…");
    free(l);
    test_env_free(env);
}

/* A pick state.db couldn't save still plays, but isn't shown as Chosen:
 * it holds for this time only. */
static void test_a_pick_that_could_not_be_saved_is_not_marked_chosen(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open(path, &db);
    free(path);
    sqlite3_exec(db,
                 "CREATE TRIGGER full BEFORE INSERT ON track_choice BEGIN SELECT RAISE(ABORT, 'disk full'); END;",
                 NULL, NULL, NULL);
    sqlite3_close(db);
    press_button(core, 2);
    for (int i = 0; i < 4; i++)
        tap(core, BS_ACTION_DOWN);
    tap(core, BS_ACTION_SELECT); /* English (SDH) */
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 6");
    char *r = remembered(env, "tmdb:1001");
    CHECK(r == NULL);
    free(r);
    press_button(core, 2);
    char *l = labels(core, 0);
    CHECK_STR(l, "Auto (English forced)|Off|English (forced)|English|*English (SDH)|Unknown 1|More languages…");
    free(l);
    test_env_free(env);
}

/* The track list shrinking under an open picker: the focus shown on the
 * last entry is the one Select acts on. */
static void test_select_acts_on_the_shown_focus_after_the_list_shrinks(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    press_button(core, 2);
    for (int i = 0; i < 6; i++)
        tap(core, BS_ACTION_DOWN); /* More languages… */
    size_t n;
    const bs_player_track *t = film_tracks(&n);
    send_tracks(core, t, 5); /* the audio, Forced and English left */
    char *l = labels(core, 0);
    CHECK_STR(l, "*Auto (English forced)|Off|English (forced)|English");
    free(l);
    CHECK_INT(overlay(core)->focus.item, 3);
    tap(core, BS_ACTION_SELECT);
    CHECK_STR(fake_player_last(&env->player, "sid"), "sid 5");
    test_env_free(env);
}

/* ---- state.db migration 7 ------------------------------------------------------------- */

static void exec_sql(sqlite3 *db, const char *sql)
{
    char *err = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "sql: %s\n", err ? err : "?");
        CHECK(false);
    }
    sqlite3_free(err);
}

static int64_t state_int(test_env *env, const char *sql)
{
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL);
    free(path);
    int64_t v = -1;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW)
            v = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return v;
}

/* A store from before ticket 50 (schema 6): its subtitle choices go back
 * to Auto, its audio choices stay, and nothing else changes. */
static void test_migration_7_keeps_audio_and_watch_state_and_drops_old_subtitles(void)
{
    test_env *env = test_env_new();
    test_env_mkdir(env, "data/bigscreen");
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    CHECK(sqlite3_open(path, &db) == SQLITE_OK);
    free(path);
    for (size_t i = 0; i < 6; i++)
        exec_sql(db, bs_state_migrations[i].sql);
    exec_sql(db, "PRAGMA user_version = 6;"
                 "INSERT INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms, watched_at_ms) "
                 "VALUES ('tmdb:1001', 1, NULL, 7200000, 1700000000000, 1700000000000),"
                 "       ('tmdb:1002', 0, 600000, 7200000, 1700000000000, NULL);"
                 "INSERT INTO series_state (key, follow_state, last_activity_ms) VALUES ('tvdb:500', 'following', 5);"
                 "INSERT INTO track_choice (key, audio_lang, sub_lang, sub_kind) VALUES"
                 "  ('tmdb:1891', 'en', 'en', 'full'),"
                 "  ('tmdb:1002', NULL, '', 'off'),"
                 "  ('tvdb:500', 'ja', 'en', 'sdh'),"
                 "  ('tmdb:603', 'fr', NULL, NULL);");
    sqlite3_close(db);

    start(env, NULL);
    CHECK(state_int(env, "PRAGMA user_version") >= 7); /* 7 ran (later ones may follow) */
    char *r = remembered(env, "tmdb:1891");
    CHECK_STR(r, "en|-|-");
    free(r);
    r = remembered(env, "tvdb:500");
    CHECK_STR(r, "ja|-|-");
    free(r);
    r = remembered(env, "tmdb:603");
    CHECK_STR(r, "fr|-|-");
    free(r);
    r = remembered(env, "tmdb:1002");
    CHECK(r == NULL); /* nothing left in it */
    free(r);
    CHECK_INT(state_int(env, "SELECT count(*) FROM track_choice"), 3);
    CHECK_INT(state_int(env, "SELECT count(*) FROM watch_state"), 2);
    CHECK_INT(state_int(env, "SELECT watched FROM watch_state WHERE key = 'tmdb:1001'"), 1);
    CHECK_INT(state_int(env, "SELECT resume_ms FROM watch_state WHERE key = 'tmdb:1002'"), 600000);
    CHECK_INT(state_int(env, "SELECT last_activity_ms FROM series_state WHERE key = 'tvdb:500'"), 5);
    /* The kept audio wins on the next play, the subtitles follow the rules. */
    play_film(env);
    CHECK_STR(fake_player_last(&env->player, "aid"), "aid 1");
    test_env_free(env);
}

/* ---- Closing (ticket 55) ------------------------------------------------------------------ */

/* Closing with the picker open (ticket 55). A stop Action never reaches
 * the session: the picker on top takes it. bs_core_closing ends the session
 * anyway, while the Player and the art workers are there, so that
 * bs_core_close, which runs after they are gone (cli.c), has nothing left
 * to end. */
static int gone_calls;
static void art_gone(void *self, bool paused)
{
    (void)self;
    (void)paused;
    gone_calls++;
}

static void test_closing_with_the_picker_open_ends_the_session_first(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    event(core, BS_PLAYER_TIME_POS, 600);
    tap(core, BS_ACTION_MENU);
    CHECK(picker_open(core));
    forget_commands(env);
    fake_artwork_reset(&env->artwork);
    /* What the window's loop sent before: the picker takes it. */
    tap(core, BS_ACTION_STOP);
    CHECK(picker_open(core));
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_PLAYING);
    CHECK_INT(fake_player_count(&env->player, "stop"), 0);

    bs_core_closing(core);
    CHECK(!picker_open(core));
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_OFF);
    CHECK(bs_model_top(model(core))->kind != BS_SCREEN_playback);
    CHECK_INT(fake_player_count(&env->player, "stop"), 1);
    CHECK(fake_artwork_has(&env->artwork, "paused no")); /* art downloads resume, while the workers are there */
    CHECK_INT(state_int(env, "SELECT resume_ms FROM watch_state WHERE key = 'tmdb:1001'"), 600000);

    /* Again is harmless. Then the CLI's order: the Player and the art
     * workers go before the core closes; the core touches neither. */
    bs_core_closing(core);
    CHECK_INT(fake_player_count(&env->player, "stop"), 1);
    bs_artwork_port gone = {.self = NULL, .set_paused = art_gone};
    env->ports.artwork = &gone;
    env->ports.player = NULL;
    gone_calls = 0;
    test_env_stop(env);
    CHECK_INT(gone_calls, 0);
    test_env_free(env);
}

/* The same with the keys overlay open over the picker: it takes every
 * Action first. */
static void test_closing_with_the_keys_overlay_over_the_picker(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env, NULL);
    play_film(env);
    tap(core, BS_ACTION_MENU);
    tap(core, BS_ACTION_SHOW_HELP);
    CHECK(picker_open(core) && model(core)->help.active);
    forget_commands(env);
    bs_core_closing(core);
    CHECK_INT(model(core)->playback.phase, BS_PLAYBACK_OFF);
    CHECK_INT(fake_player_count(&env->player, "stop"), 1);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests start on the Movies grid */
    RUN(test_the_default_tracks_are_set_before_the_unpause);
    RUN(test_forced_subtitles_come_on_for_household_audio);
    RUN(test_foreign_audio_turns_on_full_subtitles);
    RUN(test_a_list_after_the_first_frame_is_applied_when_it_arrives);
    RUN(test_a_file_without_audio_tracks_leaves_the_players_choice);
    RUN(test_the_audio_button_opens_the_audio_picker);
    RUN(test_the_subtitles_button_opens_the_subtitle_picker);
    RUN(test_menu_opens_one_picker_with_both_sections);
    RUN(test_more_languages_expands_in_place);
    RUN(test_back_closes_the_picker_without_a_change);
    RUN(test_the_picker_closes_when_the_file_ends);
    RUN(test_closing_with_the_picker_open_ends_the_session_first);
    RUN(test_closing_with_the_keys_overlay_over_the_picker);
    RUN(test_picking_a_subtitle_track_plays_and_remembers_it);
    RUN(test_picking_an_audio_track_plays_and_remembers_its_language);
    RUN(test_a_commentary_pick_is_for_this_time_only);
    RUN(test_a_remembered_choice_wins_on_the_next_play);
    RUN(test_remembered_off_wins_over_foreign_audio_subtitles);
    RUN(test_the_empire_sequence_remembers_only_the_audio);
    RUN(test_the_empire_with_the_default_config_plays_english);
    RUN(test_auto_forgets_the_subtitle_pick);
    RUN(test_a_pick_that_could_not_be_saved_is_not_marked_chosen);
    RUN(test_select_acts_on_the_shown_focus_after_the_list_shrinks);
    RUN(test_auto_forgets_the_audio_pick_and_the_subtitles_follow);
    RUN(test_a_subtitle_pick_does_not_follow_the_audio);
    RUN(test_migration_7_keeps_audio_and_watch_state_and_drops_old_subtitles);
    return test_report();
}
