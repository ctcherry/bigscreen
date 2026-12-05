/* The Series page: its information area, the main button's target (Next
 * Up: none watched, mid-Season, end of Season, never skipping ahead,
 * ignoring specials, missing, unaired, all watched), where focus starts,
 * Season tabs (specials last, only with a file), dimmed Missing / unaired
 * rows, multi-episode rows and their marks, the Follow State tag, the
 * Episode Menu, Back, and the grid's Watched tick. Actions in; the Screen
 * Model and state.db out. The fake wall clock is 2026-11-09. */
#include "series_helpers.h"

#define S(season, ep) "S" #season "·E" #ep

/* North of Night (tvdb 100): two Seasons and a special.
 *   S1·E1–E3   files
 *   S2·E1–E2   files
 *   S2·E3      aired 2026-10-01, no file  (Missing)
 *   S2·E4      file
 *   S2·E5      airs 2026-11-14, no file   (unaired)
 *   S2·E6      no air date, no file       (unaired)
 *   S0·E1      file (a special) */
static const fake_episode north_eps[] = {
    {0, 1, 1901, "Behind the Snow", "2024-12-20T02:00:00Z", 19, NULL, 20},
    {1, 1, 1101, "The Last Outpost", "2025-01-10T02:00:00Z", 11, NULL, 52},
    {1, 2, 1102, "A Voice in the Snow", "2025-01-17T02:00:00Z", 12, NULL, 49},
    {1, 3, 1103, "White Silence", "2025-01-24T02:00:00Z", 13, NULL, 51},
    {2, 1, 1201, "The Signal Below", "2026-09-17T02:00:00Z", 21, NULL, 53},
    {2, 2, 1202, "The Long Night", "2026-09-24T02:00:00Z", 22, NULL, 54},
    {2, 3, 1203, "Beyond the Pass", "2026-10-01T02:00:00Z", 0, NULL, 50},
    {2, 4, 1204, "Cold Light", "2026-10-08T02:00:00Z", 24, NULL, 50},
    {2, 5, 1205, "Ash and Ice", "2026-11-14T02:00:00Z", 0, NULL, 50},
    {2, 6, 1206, "Untitled", NULL, 0, NULL, 50},
};

/* Double Feature (tvdb 200): S1·E1 and S1·E2 on one file, then S1·E3. */
static const fake_episode double_eps[] = {
    {1, 1, 2101, "Part One", "2025-05-01T02:00:00Z", 31, NULL, 45},
    {1, 2, 2102, "Part Two", "2025-05-01T02:00:00Z", 31, NULL, 45},
    {1, 3, 2103, "Aftermath", "2025-05-08T02:00:00Z", 33, NULL, 45},
};

/* Unlucky (tvdb 300): S1·E1 missing, then S1·E2 and S1·E3 with files;
 * specials only without files. */
static const fake_episode unlucky_eps[] = {
    {0, 1, 3901, "Extra", "2025-01-01T02:00:00Z", 0, NULL, 10},
    {1, 1, 3101, "First", "2025-02-01T02:00:00Z", 0, NULL, 40},
    {1, 2, 3102, "Second", "2025-02-08T02:00:00Z", 42, NULL, 40},
    {1, 3, 3103, "Third", "2025-02-15T02:00:00Z", 43, NULL, 40},
};

/* North of Night's Media Facts, by north_eps' index: S1·E1 a 1080p file,
 * S1·E2 a 4K one; the rest have none measured. */
static const char *const north_overviews[] = {NULL, "The outpost goes quiet.", NULL, NULL, NULL,
                                              NULL, "Nobody came.",            NULL, NULL, NULL};
static const char *const north_media[] = {
    NULL,
    "{\"resolution\":\"1920x1080\",\"videoCodec\":\"x265\",\"videoBitDepth\":10,\"audioCodec\":\"EAC3\","
    "\"audioChannels\":5.1,\"audioStreamCount\":1,\"subtitles\":\"eng\",\"runTime\":\"52:00\"}",
    "{\"resolution\":\"3840x2160\",\"videoDynamicRangeType\":\"HDR10\",\"videoCodec\":\"HEVC\","
    "\"videoBitDepth\":10,\"audioCodec\":\"TrueHD Atmos\",\"audioChannels\":7.1,\"runTime\":\"49:00\"}",
    NULL, NULL, NULL, NULL, NULL, NULL, NULL,
};
static const long long north_sizes[] = {0, 2LL * 1024 * 1024 * 1024, 0, 0, 0, 0, 0, 0, 0, 0};

static fake_series library[] = {
    {.id = 1, .tvdb = 100, .title = "North of Night", .year = 2025, .poster = "p", .fanart = "f", .clearlogo = "c",
     .episodes = north_eps, .episode_count = sizeof north_eps / sizeof north_eps[0], .overviews = north_overviews,
     .media_infos = north_media, .sizes = north_sizes},
    {.id = 2, .tvdb = 200, .title = "Double Feature", .year = 2025, .episodes = double_eps,
     .episode_count = sizeof double_eps / sizeof double_eps[0]},
    {.id = 3, .tvdb = 300, .title = "Unlucky", .year = 2025, .episodes = unlucky_eps,
     .episode_count = sizeof unlucky_eps / sizeof unlucky_eps[0]},
};

static bs_core *start(test_env *env) { return start_with_series(env, library, 3); }

/* Back to the grid and in again: where a page opening puts things. */
static void reopen(bs_core *core, const char *key)
{
    press(core, BS_ACTION_BACK);
    open_series(core, key);
}

/* ---- The page ------------------------------------------------------------------ */

static void test_the_page_shows_the_series_information(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    const bs_screen_model *m = model(core);
    CHECK_INT(bs_model_top(m)->subject.kind, BS_SUBJECT_SERIES);
    CHECK_STR(bs_model_top(m)->subject.key, "tvdb:100");
    CHECK(m->info.present);
    CHECK_STR(m->info.title, "North of Night");
    CHECK_INT(m->info.year, 2025);
    CHECK_INT(m->info.season_count, 2);
    CHECK_STR(m->info.certification, "TV-14");
    CHECK(m->info.rating > 8.0 && m->info.rating < 8.2);
    CHECK_STR(m->info.overview, "About North of Night.");
    CHECK_STR(m->info.images[BS_IMAGE_POSTER], "sonarr:1:poster:p");
    CHECK_STR(m->info.images[BS_IMAGE_FANART], "sonarr:1:fanart:f");
    CHECK_STR(m->info.images[BS_IMAGE_CLEARLOGO], "sonarr:1:clearlogo:c");
    CHECK(m->info.tag == NULL); /* Automatic */
    test_env_free(env);
}

/* Media Facts: each row's line, and the Episode panel following focus
 * (the main button's Episode, none on the tabs, the focused row's). */
static void test_rows_carry_media_facts_and_the_episode_panel_follows_focus(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    const bs_screen_model *m = model(core);
    const bs_model_section *list = bs_model_find_section(m, BS_SECTION_EPISODE_LIST);
    CHECK_STR(list->items[0].media, "1080p · 5.1");
    CHECK_STR(list->items[1].media, "4K · HDR10 · Atmos");
    CHECK(list->items[2].media == NULL); /* a file nobody measured */
    /* Focus starts on Play S1·E1: the panel describes it. */
    CHECK(m->info.episode.present);
    CHECK_STR(m->info.episode.heading, "S1·E1 · The Last Outpost");
    CHECK_STR(m->info.episode.meta, "Jan 10, 2025 · 52 min");
    CHECK_STR(m->info.episode.overview, "The outpost goes quiet.");
    CHECK_STR(m->info.media_badges[0], "1080p");
    CHECK_STR(m->info.media_badges[1], "DD+ 5.1");
    CHECK(m->info.media_badges[2] == NULL);
    CHECK_STR(m->info.media, "HEVC 10-bit · 1 subtitle · 2.0 GB · 5.5 Mb/s");
    CHECK_STR(m->info.title, "North of Night"); /* the information area stays the Series' */
    press(core, BS_ACTION_DOWN); /* the tabs */
    CHECK(!model(core)->info.episode.present);
    CHECK(model(core)->info.media_badges[0] == NULL);
    press(core, BS_ACTION_DOWN); /* S1·E1 */
    press(core, BS_ACTION_DOWN); /* S1·E2 */
    m = model(core);
    CHECK_STR(m->info.episode.heading, "S1·E2 · A Voice in the Snow");
    CHECK(m->info.episode.overview == NULL);
    CHECK_STR(m->info.media_badges[0], "4K");
    CHECK_STR(m->info.media_badges[1], "HDR10");
    CHECK_STR(m->info.media_badges[2], "TrueHD Atmos 7.1");
    test_env_free(env);
}

static void test_a_missing_episodes_panel_says_so_without_media_facts(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    press(core, BS_ACTION_DOWN); /* the tabs */
    press(core, BS_ACTION_RIGHT); /* Season 2 */
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_DOWN); /* S2·E3, Missing */
    const bs_screen_model *m = model(core);
    CHECK_STR(m->info.episode.heading, "S2·E3 · Beyond the Pass");
    CHECK_STR(m->info.episode.meta, "Missing");
    CHECK_STR(m->info.episode.overview, "Nobody came.");
    CHECK(m->info.media_badges[0] == NULL);
    CHECK(m->info.media == NULL);
    const bs_model_section *list = bs_model_find_section(m, BS_SECTION_EPISODE_LIST);
    CHECK(list->items[2].media == NULL);
    test_env_free(env);
}

static void test_season_tabs_put_specials_last_and_list_that_seasons_episodes(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK_LABELS(page_tabs(core), "Season 1 | Season 2 | Specials");
    CHECK_STR(selected_tab(core), "Season 1"); /* the main button's Season */
    CHECK_LABELS(page_rows(core), S(1, 1) " | " S(1, 2) " | " S(1, 3));
    const bs_model_item *r = row(core, S(1, 1));
    CHECK_STR(r->lines[1], "The Last Outpost");
    CHECK_STR(r->lines[2], "Jan 10, 2025");
    CHECK_INT(r->runtime_min, 52);
    CHECK(!r->disabled && !r->watched);
    CHECK(select_tab(core, "Specials"));
    CHECK_LABELS(page_rows(core), S(0, 1));
    test_env_free(env);
}

/* Specials nobody downloaded don't get a tab. */
static void test_specials_without_files_get_no_tab(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:300"));
    CHECK_LABELS(page_tabs(core), "Season 1");
    test_env_free(env);
}

static void test_missing_and_unaired_rows_are_dimmed_and_say_why(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(select_tab(core, "Season 2"));
    CHECK_LABELS(page_rows(core), S(2, 1) " | " S(2, 2) " | " S(2, 3) " | " S(2, 4) " | " S(2, 5) " | " S(2, 6));
    const bs_model_item *missing = row(core, S(2, 3)), *soon = row(core, S(2, 5)), *tba = row(core, S(2, 6));
    CHECK(missing->disabled);
    CHECK_STR(missing->lines[1], "Beyond the Pass");
    CHECK_STR(missing->lines[2], "Missing");
    CHECK(soon->disabled);
    CHECK_STR(soon->lines[2], "Airs 14 Nov");
    CHECK(tba->disabled);
    CHECK_STR(tba->lines[2], "Not aired yet");
    CHECK(!row(core, S(2, 4))->disabled);
    /* Select on a dimmed row does nothing; focus stays. */
    CHECK(focus_row(core, "Season 2", S(2, 3)));
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(focused_line(core), S(2, 3));
    test_env_free(env);
}

/* Codex KS01: with only time passing, S2·E5 turns from "Airs 14 Nov" to
 * Missing at its air time (2026-11-14T02:00Z), on an open page. The UI
 * loop sleeps until the core's deadline and ticks it (ADR 0004). */
static void test_an_unaired_row_turns_missing_at_its_air_time(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(select_tab(core, "Season 2"));
    CHECK_STR(row(core, S(2, 5))->lines[2], "Airs 14 Nov");
    int64_t air = 1794621600000LL; /* 2026-11-14T02:00:00Z */
    int64_t end = env->clock.monotonic_ms + (air - env->clock.wall_ms);
    /* Every deadline up to the air time (the syncs' checks, unchanged), then
     * the clock just short of it: still unaired. */
    for (int64_t dl; (dl = bs_core_next_deadline_ms(core)) >= 0 && dl < end;) {
        if (dl > env->clock.monotonic_ms)
            fake_clock_advance(&env->clock, dl - env->clock.monotonic_ms);
        bs_core_tick(core);
    }
    CHECK_STR(row(core, S(2, 5))->lines[2], "Airs 14 Nov");
    /* The page's air time is the next deadline. */
    CHECK_INT(bs_core_next_deadline_ms(core), end);
    fake_clock_advance(&env->clock, end - env->clock.monotonic_ms);
    bs_core_tick(core);
    CHECK_STR(row(core, S(2, 5))->lines[2], "Missing");
    CHECK_STR(row(core, S(2, 6))->lines[2], "Not aired yet");
    test_env_free(env);
}

/* ---- The main button ------------------------------------------------------------- */

static void test_with_nothing_watched_the_main_button_plays_s1e1_and_has_focus(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK_STR(main_label(core), "Play " S(1, 1));
    CHECK(main_button(core)->primary && !main_button(core)->disabled);
    CHECK_INT(main_button(core)->subject.kind, BS_SUBJECT_EPISODE);
    CHECK_STR(main_button(core)->subject.key, "tvdb:100:ep:1101");
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    test_env_free(env);
}

static void test_the_main_button_follows_next_up_through_a_season_and_into_the_next(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(mark_row(core, "Season 1", S(1, 1)));
    CHECK(mark_row(core, "Season 1", S(1, 2)));
    CHECK_STR(main_label(core), "Play " S(1, 3)); /* mid-Season, updated at once */
    CHECK(mark_row(core, "Season 1", S(1, 3)));
    CHECK_STR(main_label(core), "Play " S(2, 1)); /* end of Season */
    reopen(core, "tvdb:100");
    CHECK_STR(selected_tab(core), "Season 2");
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    test_env_free(env);
}

/* Skipped Episodes behind the furthest-along Watched one are ignored, and
 * specials never move Next Up. */
static void test_next_up_never_skips_back_and_ignores_specials(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(mark_row(core, "Specials", S(0, 1)));
    CHECK_STR(main_label(core), "Play " S(1, 1));
    CHECK(mark_row(core, "Season 1", S(1, 2)));
    CHECK_STR(main_label(core), "Play " S(1, 3)); /* S1·E1 skipped */
    test_env_free(env);
}

static void test_a_missing_next_up_disables_the_button_and_focuses_the_next_playable_episode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(mark_row(core, "Season 2", S(2, 2)));
    reopen(core, "tvdb:100");
    CHECK_STR(main_label(core), S(2, 3) " missing");
    CHECK(main_button(core)->disabled && !main_button(core)->primary);
    CHECK_INT(focused_section(core), BS_SECTION_EPISODE_LIST);
    CHECK_STR(selected_tab(core), "Season 2");
    CHECK_STR(focused_line(core), S(2, 4));
    /* The disabled button can't take focus. */
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_UP);
    CHECK_INT(focused_section(core), BS_SECTION_TABS);
    test_env_free(env);
}

static void test_a_missing_s1e1_with_nothing_watched(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:300"));
    CHECK_STR(main_label(core), S(1, 1) " missing");
    CHECK_STR(focused_line(core), S(1, 2));
    test_env_free(env);
}

static void test_an_unaired_next_up_names_its_air_date(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(mark_row(core, "Season 2", S(2, 4)));
    reopen(core, "tvdb:100");
    CHECK_STR(main_label(core), S(2, 5) " · Airs 14 Nov");
    CHECK(main_button(core)->disabled);
    /* Nothing playable after it: focus goes to the nearest one before. */
    CHECK_INT(focused_section(core), BS_SECTION_EPISODE_LIST);
    CHECK_STR(focused_line(core), S(2, 4));
    test_env_free(env);
}

/* Once everything up to the last Episode is Watched, the button offers the
 * first Episode again. */
static void test_with_everything_watched_the_button_offers_the_start_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:200"));
    CHECK(mark_row(core, "Season 1", S(1, 3)));
    CHECK_STR(main_label(core), "Play " S(1, 1) "–E2");
    test_env_free(env);
}

static void test_select_on_the_main_button_or_a_row_plays_that_episode(void)
{
    /* Playback is ticket 14's (test_autoplay.c); here, Select reaches it
     * with the right Episode, and Back comes back to the page. */
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_STR(model(core)->playback.subject.key, "tvdb:100:ep:1101");
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK(focus_row(core, "Season 1", S(1, 2)));
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_STR(model(core)->playback.subject.key, "tvdb:100:ep:1102");
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(focused_line(core), S(1, 2));
    test_env_free(env);
}

/* first / last (Home and End on a keyboard) in the Episode list: the ends of
 * the selected Season (CS-4). */
static void test_first_and_last_go_to_the_ends_of_the_episode_list(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(focus_row(core, "Season 2", S(2, 2)));
    press(core, BS_ACTION_LAST);
    CHECK_INT(focused_section(core), BS_SECTION_EPISODE_LIST);
    CHECK_STR(focused_line(core), S(2, 6)); /* an unaired row is still a row */
    uint64_t r0 = model(core)->revision;
    press(core, BS_ACTION_LAST); /* already there: nothing changes */
    CHECK(model(core)->revision == r0);
    press(core, BS_ACTION_FIRST);
    CHECK_STR(focused_line(core), S(2, 1));
    CHECK_STR(selected_tab(core), "Season 2");
    test_env_free(env);
}

/* Nothing on the main button or the Season tabs (batch 12 answer 5). */
static void test_first_and_last_do_nothing_on_the_button_and_the_tabs(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    uint64_t r0 = model(core)->revision;
    press(core, BS_ACTION_FIRST);
    press(core, BS_ACTION_LAST);
    CHECK(model(core)->revision == r0);
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    CHECK(select_tab(core, "Season 2"));
    uint64_t r1 = model(core)->revision;
    press(core, BS_ACTION_FIRST);
    press(core, BS_ACTION_LAST);
    CHECK(model(core)->revision == r1);
    CHECK_INT(focused_section(core), BS_SECTION_TABS);
    CHECK_STR(selected_tab(core), "Season 2");
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    test_env_free(env);
}

/* ---- Multi-episode files --------------------------------------------------------- */

static void test_a_multi_episode_file_is_one_row_labelled_with_its_range(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:200"));
    CHECK_LABELS(page_rows(core), S(1, 1) "–E2 | " S(1, 3));
    const bs_model_item *r = row(core, S(1, 1) "–E2");
    CHECK_STR(r->lines[1], "Part One / Part Two");
    CHECK_INT(r->runtime_min, 90);
    CHECK_STR(r->subject.key, "tvdb:200:ep:2101");
    CHECK_STR(main_label(core), "Play " S(1, 1) "–E2");
    test_env_free(env);
}

static void test_marking_a_multi_episode_row_marks_every_episode_on_the_file(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:200"));
    CHECK(mark_row(core, "Season 1", S(1, 1) "–E2"));
    CHECK_INT(watched_of(env, "tvdb:200:ep:2101"), 1);
    CHECK_INT(watched_of(env, "tvdb:200:ep:2102"), 1);
    CHECK(row(core, S(1, 1) "–E2")->watched);
    CHECK_STR(main_label(core), "Play " S(1, 3));
    CHECK_STR(focused_line(core), S(1, 1) "–E2"); /* focus stays on the row */
    CHECK(menu_choose(core, "Mark unwatched"));
    CHECK_INT(watched_of(env, "tvdb:200:ep:2101"), 0);
    CHECK_INT(watched_of(env, "tvdb:200:ep:2102"), 0);
    CHECK_STR(main_label(core), "Play " S(1, 1) "–E2");
    test_env_free(env);
}

/* Only one Episode of the file Watched (e.g. marked in an earlier version):
 * the row isn't Watched yet, and Next Up is the next Episode on it. */
static void test_a_partly_watched_multi_episode_file(void)
{
    test_env *env = test_env_new();
    start(env);
    bs_core *core = restart_with_state(env, "INSERT INTO watch_state (key, watched) VALUES (?1, 1)",
                                       "tvdb:200:ep:2101");
    CHECK(open_series(core, "tvdb:200"));
    CHECK(!row(core, S(1, 1) "–E2")->watched);
    CHECK_STR(main_label(core), "Play " S(1, 1) "–E2");
    CHECK_STR(main_button(core)->subject.key, "tvdb:200:ep:2102");
    test_env_free(env);
}

/* ---- Menu, Follow State, Back, the grid tick ----------------------------------- */

/* The Menu on the main button names the Episode, not the button's label. */
static void test_the_menu_on_the_main_button_is_headed_by_its_episode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK_INT(focused_section(core), BS_SECTION_BUTTONS);
    press(core, BS_ACTION_MENU);
    CHECK_INT(model(core)->overlay.active, 1);
    CHECK_STR(model(core)->overlay.title, S(1, 1) " · The Last Outpost");
    test_env_free(env);
}

static void test_the_episode_menu_offers_marks_and_series_rows_but_not_go_to_series_on_its_own_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:100"));
    CHECK(focus_row(core, "Season 1", S(1, 1)));
    press(core, BS_ACTION_MENU);
    CHECK_INT(model(core)->overlay.active, 1);
    CHECK_STR(model(core)->overlay.title, S(1, 1) " · The Last Outpost"); /* the Episode, not the row's label */
    CHECK_LABELS(bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS), "Mark watched | Mark Series watched | Follow | Ignore");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(watched_of(env, "tvdb:100:ep:1101"), 1);
    CHECK(row(core, S(1, 1))->watched);
    press(core, BS_ACTION_MENU);
    CHECK_LABELS(bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS), "Mark unwatched | Mark Series watched | Mark Series unwatched | Follow | Ignore");
    press(core, BS_ACTION_BACK);
    CHECK_INT(model(core)->overlay.active, 0);
    test_env_free(env);
}

static void test_a_resume_point_shows_as_a_bar_on_the_row(void)
{
    test_env *env = test_env_new();
    start(env);
    bs_core *core = restart_with_state(
        env, "INSERT INTO watch_state (key, watched, resume_ms, duration_ms) VALUES (?1, 0, 1560000, 3120000)",
        "tvdb:100:ep:1102");
    CHECK(open_series(core, "tvdb:100"));
    const bs_model_item *r = row(core, S(1, 2));
    CHECK(r->progress > 0.49 && r->progress < 0.51);
    CHECK(!r->watched);
    test_env_free(env);
}

static void test_the_follow_state_tag_shows_when_not_automatic(void)
{
    test_env *env = test_env_new();
    start(env);
    bs_core *core = restart_with_state(env, "INSERT INTO series_state (key, follow_state) VALUES (?1, 'following')",
                                       "tvdb:100");
    CHECK(open_series(core, "tvdb:100"));
    CHECK_STR(model(core)->info.tag, "Following");
    core = restart_with_state(env, "UPDATE series_state SET follow_state = 'ignored' WHERE key = ?1", "tvdb:100");
    CHECK(open_series(core, "tvdb:100"));
    CHECK_STR(model(core)->info.tag, "Ignored");
    test_env_free(env);
}

static void test_back_returns_to_the_grid_on_the_same_poster(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:300"));
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_series_grid);
    const bs_model_item *item = bs_model_focused(model(core));
    CHECK(item && strcmp(item->subject.key, "tvdb:300") == 0);
    test_env_free(env);
}

static void test_the_grid_ticks_a_series_once_every_regular_episode_with_a_file_is_watched(void)
{
    test_env *env = test_env_new();
    bs_core *core = start(env);
    CHECK(open_series(core, "tvdb:200"));
    CHECK(mark_row(core, "Season 1", S(1, 1) "–E2"));
    press(core, BS_ACTION_BACK);
    CHECK(!grid_item(core, "tvdb:200")->watched);
    CHECK(open_series(core, "tvdb:200"));
    CHECK(mark_row(core, "Season 1", S(1, 3)));
    press(core, BS_ACTION_BACK);
    CHECK(grid_item(core, "tvdb:200")->watched);
    CHECK(!grid_item(core, "tvdb:100")->watched);
    test_env_free(env);
}

int main(void)
{
    RUN(test_the_page_shows_the_series_information);
    RUN(test_rows_carry_media_facts_and_the_episode_panel_follows_focus);
    RUN(test_a_missing_episodes_panel_says_so_without_media_facts);
    RUN(test_season_tabs_put_specials_last_and_list_that_seasons_episodes);
    RUN(test_specials_without_files_get_no_tab);
    RUN(test_missing_and_unaired_rows_are_dimmed_and_say_why);
    RUN(test_an_unaired_row_turns_missing_at_its_air_time);
    RUN(test_with_nothing_watched_the_main_button_plays_s1e1_and_has_focus);
    RUN(test_the_main_button_follows_next_up_through_a_season_and_into_the_next);
    RUN(test_next_up_never_skips_back_and_ignores_specials);
    RUN(test_a_missing_next_up_disables_the_button_and_focuses_the_next_playable_episode);
    RUN(test_a_missing_s1e1_with_nothing_watched);
    RUN(test_an_unaired_next_up_names_its_air_date);
    RUN(test_with_everything_watched_the_button_offers_the_start_again);
    RUN(test_select_on_the_main_button_or_a_row_plays_that_episode);
    RUN(test_a_multi_episode_file_is_one_row_labelled_with_its_range);
    RUN(test_marking_a_multi_episode_row_marks_every_episode_on_the_file);
    RUN(test_a_partly_watched_multi_episode_file);
    RUN(test_the_menu_on_the_main_button_is_headed_by_its_episode);
    RUN(test_the_episode_menu_offers_marks_and_series_rows_but_not_go_to_series_on_its_own_page);
    RUN(test_a_resume_point_shows_as_a_bar_on_the_row);
    RUN(test_the_follow_state_tag_shows_when_not_automatic);
    RUN(test_back_returns_to_the_grid_on_the_same_poster);
    RUN(test_the_grid_ticks_a_series_once_every_regular_episode_with_a_file_is_watched);
    RUN(test_first_and_last_go_to_the_ends_of_the_episode_list);
    RUN(test_first_and_last_do_nothing_on_the_button_and_the_tabs);
    return test_report();
}
