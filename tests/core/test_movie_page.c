/* The Movie page, the Menu overlay and manual marks: what the page shows
 * (information area, buttons), Back and focus return, the Menu's entries
 * and overlay focus, and marks reaching state.db and the posters at once.
 * Actions in; the Screen Model and state.db out. */
#include <sqlite3.h>
#include <stdlib.h>

#include "../test.h"
#include "core/tunables.h"
#include "harness.h"

#define COLS BS_POSTER_GRID_COLUMNS
#define NO_ROW (-2)

/* ---- Driving it ------------------------------------------------------------ */

/* `count` Movies "Movie 01".. (tmdb 1001..), all with files, A–Z = index order. */
static bs_core *start_with_movies(test_env *env, size_t count)
{
    fake_movie *movies = bs_xcalloc(count, sizeof *movies);
    char **titles = bs_xcalloc(count, sizeof *titles);
    for (size_t i = 0; i < count; i++) {
        titles[i] = bs_xasprintf("Movie %02zu", i + 1);
        movies[i] = (fake_movie){.tmdb = 1001 + (long long)i, .title = titles[i], .year = 2000,
                                 .file = "/m/x.mkv", .date_added = "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&env->http, movies, count);
    for (size_t i = 0; i < count; i++)
        free(titles[i]);
    free(titles);
    free(movies);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }

static void press_n(bs_core *core, bs_action action, int n)
{
    while (n-- > 0)
        press(core, action);
}

static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

static const char *focused_line(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(model(core));
    return item ? item->lines[0] : NULL;
}

static const char *overlay_focused_line(bs_core *core)
{
    const bs_model_item *item = bs_model_overlay_focused(model(core));
    return item ? item->lines[0] : NULL;
}

static const bs_model_section *buttons(bs_core *core) { return bs_model_find_section(model(core), BS_SECTION_BUTTONS); }
static const bs_model_section *menu_entries(bs_core *core)
{
    return bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
}

/* The labels of a section's items, joined with " | ". */
static char *labels(const bs_model_section *s)
{
    char *out = bs_xstrdup("");
    for (size_t i = 0; s && i < s->item_count; i++) {
        char *next = bs_xasprintf("%s%s%s", out, i ? " | " : "", s->items[i].lines[0] ? s->items[i].lines[0] : "");
        free(out);
        out = next;
    }
    return out;
}

#define CHECK_LABELS(section, expected)                                                    \
    do {                                                                                   \
        char *l_ = labels(section);                                                        \
        CHECK_STR(l_, (expected));                                                         \
        free(l_);                                                                          \
    } while (0)

/* The grid's item at `index` (the grid must be the content screen). */
static const bs_model_item *poster(bs_core *core, int index)
{
    const bs_model_section *g = bs_model_find_section(model(core), BS_SECTION_GRID);
    return g && index >= 0 && (size_t)index < g->item_count ? &g->items[index] : NULL;
}

/* ---- state.db ----------------------------------------------------------------- */

static sqlite3 *open_state(test_env *env, int flags)
{
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, flags, NULL);
    free(path);
    return db;
}

/* A watch_state column for `key`: NO_ROW without a row, -1 for NULL. */
static int64_t watch_column(test_env *env, const char *column, const char *key)
{
    sqlite3 *db = open_state(env, SQLITE_OPEN_READONLY);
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

/* What an earlier session's playback left in state.db: stops the core,
 * writes the row and starts it again (on the local catalog). */
static bs_core *restart_with_watch_state(test_env *env, const char *key, bool watched, int64_t resume_ms,
                                         int64_t duration_ms)
{
    test_env_stop(env);
    sqlite3 *db = open_state(env, SQLITE_OPEN_READWRITE);
    sqlite3_stmt *st;
    sqlite3_prepare_v2(db,
                       "INSERT OR REPLACE INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms)"
                       " VALUES (?1, ?2, ?3, ?4, ?5)",
                       -1, &st, NULL);
    sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, watched);
    if (resume_ms > 0)
        sqlite3_bind_int64(st, 3, resume_ms);
    else
        sqlite3_bind_null(st, 3);
    sqlite3_bind_int64(st, 4, duration_ms);
    sqlite3_bind_int64(st, 5, env->clock.wall_ms - 3600000);
    CHECK(sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    sqlite3_close(db);
    return test_env_start(env);
}

#define HOUR_MS 3600000LL
#define RESUME_1_12_40 ((1 * 3600 + 12 * 60 + 40) * 1000LL)

/* ---- Opening the page ------------------------------------------------------ */

/* The grids' sort/filter hint, last in the Menu on a poster. */
#define HINT "Sort and filter (header above the grid)"

static void test_select_on_a_poster_opens_its_movie_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 10);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(m->screen_count, 2);
    CHECK_INT(bs_model_top(m)->subject.kind, BS_SUBJECT_MOVIE);
    CHECK_STR(bs_model_top(m)->subject.key, "tmdb:1002");
    CHECK(m->info.present);
    CHECK_STR(m->info.title, "Movie 02");
    CHECK_STR(m->info.subject.key, "tmdb:1002");
    CHECK(!m->overlay.active);
    CHECK(bs_model_find_section(m, BS_SECTION_GRID) == NULL); /* the page's own content only */
    test_env_free(env);
}

/* A Radarr v6 entry with every field the page shows. */
static const char realistic_movie[] =
    "[{\"title\":\"Amélie\",\"sortTitle\":\"amelie\","
    "\"overview\":\"A shy waitress decides to change the lives of those around her.\","
    "\"images\":[{\"coverType\":\"poster\",\"url\":\"/MediaCover/7/poster.jpg?lastWrite=638431234\"},"
    "{\"coverType\":\"fanart\",\"url\":\"/MediaCover/7/fanart.jpg?lastWrite=638431999\"},"
    "{\"coverType\":\"clearlogo\",\"url\":\"/MediaCover/7/clearlogo.png?lastWrite=55\"}],"
    "\"year\":2001,\"hasFile\":true,\"monitored\":false,\"runtime\":122,"
    "\"imdbId\":\"tt0211915\",\"tmdbId\":194,\"certification\":\"R\","
    "\"ratings\":{\"imdb\":{\"votes\":800000,\"value\":8.3},\"tmdb\":{\"votes\":10000,\"value\":7.9}},"
    "\"movieFile\":{\"id\":70,\"movieId\":7,\"path\":\"/data/movies/Amelie.mkv\",\"size\":8123456789,"
    "\"dateAdded\":\"2025-03-04T05:06:07Z\"},\"id\":7}]";

/* The information area carries what Catalog Sync extracted (these were
 * catalog.db column checks in test_catalog_sync.c). */
static void test_the_information_area_has_the_movies_details_and_art(void)
{
    test_env *env = test_env_new();
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200, realistic_movie);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_SELECT);
    const bs_model_info *info = &model(core)->info;
    CHECK(info->present);
    CHECK_STR(info->title, "Amélie");
    CHECK_INT(info->year, 2001);
    CHECK_INT(info->runtime_min, 122);
    CHECK(info->rating > 8.29 && info->rating < 8.31); /* IMDb first */
    CHECK_STR(info->certification, "R");
    CHECK_STR(info->overview, "A shy waitress decides to change the lives of those around her.");
    CHECK_STR(info->images[BS_IMAGE_POSTER], "radarr:7:poster:638431234");
    CHECK_STR(info->images[BS_IMAGE_FANART], "radarr:7:fanart:638431999");
    CHECK_STR(info->images[BS_IMAGE_CLEARLOGO], "radarr:7:clearlogo:55");
    CHECK(info->media_badges[0] == NULL); /* no mediaInfo: only the size */
    CHECK_STR(info->media, "7.6 GB");
    test_env_free(env);
}

/* Media Facts: the badges and details line from the file's mediaInfo and
 * size; a file Radarr hasn't measured shows only its size. */
static void test_the_information_area_has_the_files_media_facts(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {
        {.tmdb = 1, .title = "Measured", .year = 2000, .file = "/m/a.mkv", .date_added = "2026-01-01T00:00:00Z",
         .size = 63470LL * 1024 * 1024,
         .media_info = "{\"resolution\":\"3840x1600\",\"videoDynamicRangeType\":\"DV HDR10\","
                       "\"videoCodec\":\"x265\",\"videoBitDepth\":10,\"audioCodec\":\"TrueHD Atmos\","
                       "\"audioChannels\":7.1,\"audioStreamCount\":3,\"subtitles\":\"eng/fre\","
                       "\"runTime\":\"2:16:18\",\"videoFps\":23.976}"},
        {.tmdb = 2, .title = "Unmeasured", .year = 2000, .file = "/m/b.mkv", .date_added = "2026-01-01T00:00:00Z",
         .size = 700LL * 1024 * 1024},
    };
    fake_radarr_serve_movies(&env->http, movies, 2);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_SELECT);
    const bs_model_info *info = &model(core)->info;
    CHECK_STR(info->title, "Measured");
    CHECK_STR(info->media_badges[0], "4K");
    CHECK_STR(info->media_badges[1], "DV HDR10");
    CHECK_STR(info->media_badges[2], "TrueHD Atmos 7.1");
    CHECK_STR(info->media, "HEVC 10-bit · 3 audio tracks · 2 subtitles · 62 GB · 65 Mb/s");
    CHECK(!info->episode.present);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT);
    info = &model(core)->info;
    CHECK_STR(info->title, "Unmeasured");
    CHECK(info->media_badges[0] == NULL);
    CHECK_STR(info->media, "700 MB");
    test_env_free(env);
}

static void test_rating_falls_back_to_tmdb_and_missing_details_are_empty(void)
{
    test_env *env = test_env_new();
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200,
                      "[{\"id\":1,\"tmdbId\":5,\"title\":\"Four Rooms\",\"hasFile\":true,"
                      "\"movieFile\":{\"path\":\"/m/f.mkv\",\"dateAdded\":\"2026-01-01T00:00:00Z\"},"
                      "\"ratings\":{\"tmdb\":{\"value\":6.1}}}]");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_SELECT);
    const bs_model_info *info = &model(core)->info;
    CHECK(info->rating > 6.09 && info->rating < 6.11);
    CHECK_INT(info->year, 0);
    CHECK_INT(info->runtime_min, 0);
    CHECK(info->certification == NULL);
    CHECK(info->overview == NULL);
    CHECK(info->images[BS_IMAGE_FANART] == NULL);
    CHECK(info->images[BS_IMAGE_CLEARLOGO] == NULL);
    CHECK(info->images[BS_IMAGE_POSTER] != NULL); /* a title card stands in */
    test_env_free(env);
}

/* ---- Buttons ---------------------------------------------------------------- */

static void test_an_unstarted_movie_offers_play_with_focus_on_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3);
    press(core, BS_ACTION_SELECT);
    const bs_model_section *b = buttons(core);
    CHECK_LABELS(b, "Play | Mark watched");
    if (b && b->item_count == 2) {
        CHECK(b->items[0].primary);
        CHECK(!b->items[1].primary);
    }
    CHECK_STR(focused_line(core), "Play");
    test_env_free(env);
}

static void test_a_resume_point_offers_resume_and_play_from_start(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1001", false, RESUME_1_12_40, 2 * HOUR_MS);
    press(core, BS_ACTION_SELECT);
    const bs_model_section *b = buttons(core);
    CHECK_LABELS(b, "Resume from 1:12:40 | Play from start | Mark watched");
    if (b && b->item_count == 3) {
        CHECK(b->items[0].primary);
        CHECK(!b->items[1].primary && !b->items[2].primary);
    }
    CHECK_STR(focused_line(core), "Resume from 1:12:40");
    test_env_free(env);
}

static void test_a_short_resume_point_reads_minutes_and_seconds(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1001", false, (12 * 60 + 5) * 1000, 2 * HOUR_MS);
    press(core, BS_ACTION_SELECT);
    CHECK_STR(focused_line(core), "Resume from 12:05");
    test_env_free(env);
}

static void test_a_watched_movie_offers_play_and_mark_unwatched(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1001", true, 0, 2 * HOUR_MS);
    press(core, BS_ACTION_SELECT);
    CHECK_LABELS(buttons(core), "Play | Mark unwatched");
    test_env_free(env);
}

static void test_buttons_move_left_and_right_without_wrapping(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1001", false, RESUME_1_12_40, 2 * HOUR_MS);
    press(core, BS_ACTION_SELECT);
    press_n(core, BS_ACTION_RIGHT, 5);
    CHECK_STR(focused_line(core), "Mark watched");
    press(core, BS_ACTION_LEFT);
    CHECK_STR(focused_line(core), "Play from start");
    press_n(core, BS_ACTION_LEFT, 5);
    CHECK_STR(focused_line(core), "Resume from 1:12:40");
    press_n(core, BS_ACTION_UP, 2);
    press_n(core, BS_ACTION_DOWN, 2);
    CHECK_STR(focused_line(core), "Resume from 1:12:40");
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK(!model(core)->rail.focused); /* the rail is only beside a section's root */
    test_env_free(env);
}

/* ---- Back ---------------------------------------------------------------------- */

static void test_back_returns_to_the_grid_on_the_same_poster(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press(core, BS_ACTION_DOWN);
    press_n(core, BS_ACTION_RIGHT, 2); /* index COLS + 2 */
    press(core, BS_ACTION_SELECT);
    CHECK_STR(model(core)->info.title, "Movie 10");
    press(core, BS_ACTION_RIGHT); /* move about on the page first */
    press(core, BS_ACTION_BACK);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK_INT(m->screen_count, 1);
    CHECK_INT(m->focus.item, COLS + 2);
    CHECK_STR(focused_line(core), "Movie 10");
    CHECK(!m->rail.focused);
    CHECK(!m->info.present);
    /* ...and the next Back goes to the rail, as on any section root. */
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->rail.focused);
    test_env_free(env);
}

/* ---- The Menu overlay ---------------------------------------------------------- */

static void test_menu_on_a_poster_opens_the_overlay_for_that_movie(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 10);
    press_n(core, BS_ACTION_RIGHT, 3);
    press(core, BS_ACTION_MENU);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    CHECK_STR(bs_model_top(m)->subject.key, "tmdb:1004");
    CHECK(m->overlay.active);
    CHECK_INT(m->overlay.kind, BS_SCREEN_menu);
    CHECK_STR(m->overlay.title, "Movie 04");
    CHECK_LABELS(menu_entries(core), "Mark watched | " HINT);
    CHECK_STR(overlay_focused_line(core), "Mark watched");
    /* The grid is still the content, drawn beneath, with no focus of its own. */
    CHECK(bs_model_content(m) && bs_model_content(m)->kind == BS_SCREEN_movies_grid);
    CHECK(bs_model_find_section(m, BS_SECTION_GRID) != NULL);
    CHECK_INT(m->focus.section, -1);
    CHECK_INT(m->focus.item, -1);
    test_env_free(env);
}

static void test_the_menu_offers_unwatched_and_play_from_start_by_watch_state(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    restart_with_watch_state(env, "tmdb:1001", true, 0, 2 * HOUR_MS);
    bs_core *core = restart_with_watch_state(env, "tmdb:1002", false, RESUME_1_12_40, 2 * HOUR_MS);
    press(core, BS_ACTION_MENU);
    CHECK_LABELS(menu_entries(core), "Mark unwatched | " HINT);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_MENU);
    CHECK_LABELS(menu_entries(core), "Mark watched | Play from start | " HINT);
    test_env_free(env);
}

static void test_back_closes_the_menu_with_focus_on_the_same_poster(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_BACK);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(!m->overlay.active);
    CHECK_INT(m->focus.item, COLS + 1);
    CHECK(!m->rail.focused); /* Back closed the Menu and did nothing else */
    CHECK_INT(watch_column(env, "watched", "tmdb:1009"), NO_ROW);
    test_env_free(env);
}

static void test_the_overlay_has_the_focus_while_it_is_up(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 20);
    bs_core *core = restart_with_watch_state(env, "tmdb:1002", false, RESUME_1_12_40, 2 * HOUR_MS);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_DOWN);
    CHECK_STR(overlay_focused_line(core), "Play from start");
    press_n(core, BS_ACTION_DOWN, 3); /* never wraps */
    CHECK_STR(overlay_focused_line(core), HINT);
    press_n(core, BS_ACTION_LEFT, 3); /* the grid beneath doesn't move */
    press_n(core, BS_ACTION_UP, 3);
    CHECK_STR(overlay_focused_line(core), "Mark watched");
    press(core, BS_ACTION_BACK);
    CHECK_INT(model(core)->focus.item, 1);
    CHECK(!model(core)->rail.focused);
    test_env_free(env);
}

static void test_menu_again_closes_the_menu(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3);
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_MENU);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(!model(core)->overlay.active);
    test_env_free(env);
}

static void test_mark_watched_from_the_menu_ticks_the_poster_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 20);
    press_n(core, BS_ACTION_RIGHT, 4);
    CHECK(!poster(core, 4)->watched);
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_SELECT); /* Mark watched */
    const bs_screen_model *m = model(core);
    CHECK(!m->overlay.active);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK_INT(m->focus.item, 4); /* back on the same poster */
    CHECK(poster(core, 4)->watched);
    CHECK(!poster(core, 3)->watched);
    CHECK_INT(watch_column(env, "watched", "tmdb:1005"), 1);
    CHECK_INT(watch_column(env, "watched_at_ms", "tmdb:1005"), env->clock.wall_ms);
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1005"), -1);
    /* ...and it is remembered. */
    test_env_stop(env);
    core = test_env_start(env);
    CHECK(poster(core, 4)->watched);
    test_env_free(env);
}

static void test_mark_watched_clears_the_resume_point(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1001", false, 30 * 60000, 2 * HOUR_MS);
    CHECK(poster(core, 0)->progress > 0.249 && poster(core, 0)->progress < 0.251); /* the amber bar */
    CHECK(!poster(core, 0)->watched);
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_SELECT); /* Mark watched */
    CHECK(poster(core, 0)->watched);
    CHECK(poster(core, 0)->progress == 0);
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), -1);
    CHECK_INT(watch_column(env, "duration_ms", "tmdb:1001"), 2 * HOUR_MS); /* kept */
    test_env_free(env);
}

static void test_mark_unwatched_clears_watched_and_the_resume_point(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1001", true, 30 * 60000, 2 * HOUR_MS);
    CHECK(poster(core, 0)->watched);
    press(core, BS_ACTION_MENU);
    CHECK_LABELS(menu_entries(core), "Mark unwatched | Play from start | " HINT);
    press(core, BS_ACTION_SELECT);
    CHECK(!poster(core, 0)->watched);
    CHECK(poster(core, 0)->progress == 0);
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
    CHECK_INT(watch_column(env, "resume_ms", "tmdb:1001"), -1);
    CHECK_INT(watch_column(env, "watched_at_ms", "tmdb:1001"), -1);
    test_env_free(env);
}

/* Without a duration from playback, the bar is the Resume Point over the
 * runtime Radarr gives (the fake's Movies run 120 min). */
static void test_the_bar_uses_the_runtime_when_playback_never_measured_a_duration(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1003", false, 90 * 60000, 0);
    CHECK(poster(core, 2)->progress > 0.749 && poster(core, 2)->progress < 0.751);
    test_env_free(env);
}

/* ---- The Menu on the Movie page ------------------------------------------------- */

static void test_menu_on_the_page_is_for_the_movie_and_back_keeps_the_page(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 5);
    press_n(core, BS_ACTION_RIGHT, 2);
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_RIGHT); /* on Mark watched */
    press(core, BS_ACTION_MENU);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_menu);
    CHECK_STR(bs_model_top(m)->subject.key, "tmdb:1003");
    CHECK_STR(m->overlay.title, "Movie 03");
    CHECK(m->info.present); /* the page is still drawn beneath */
    CHECK_INT(m->focus.item, -1);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_INT(model(core)->screen_count, 2);
    CHECK_STR(focused_line(core), "Mark watched");
    test_env_free(env);
}

static void test_marking_from_the_page_menu_updates_the_page_and_the_grid(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 5);
    bs_core *core = restart_with_watch_state(env, "tmdb:1002", false, RESUME_1_12_40, 2 * HOUR_MS);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT);
    CHECK_LABELS(buttons(core), "Resume from 1:12:40 | Play from start | Mark watched");
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_SELECT); /* Mark watched */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_LABELS(buttons(core), "Play | Mark unwatched");
    CHECK_STR(focused_line(core), "Play");
    press(core, BS_ACTION_BACK);
    CHECK_INT(model(core)->focus.item, 1);
    CHECK(poster(core, 1)->watched);
    CHECK(poster(core, 1)->progress == 0);
    test_env_free(env);
}

static void test_the_mark_button_flips_and_keeps_focus(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 3);
    bs_core *core = restart_with_watch_state(env, "tmdb:1001", false, RESUME_1_12_40, 2 * HOUR_MS);
    press(core, BS_ACTION_SELECT);
    press_n(core, BS_ACTION_RIGHT, 2);
    press(core, BS_ACTION_SELECT); /* Mark watched */
    CHECK_LABELS(buttons(core), "Play | Mark unwatched");
    CHECK_STR(focused_line(core), "Mark unwatched");
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 1);
    press(core, BS_ACTION_SELECT); /* Mark unwatched */
    CHECK_LABELS(buttons(core), "Play | Mark watched");
    CHECK_STR(focused_line(core), "Mark watched");
    CHECK_INT(watch_column(env, "watched", "tmdb:1001"), 0);
    test_env_free(env);
}

/* ---- Overlays and the rail ------------------------------------------------------ */

static void test_menu_does_nothing_on_the_rail_or_an_empty_grid(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 0);
    press(core, BS_ACTION_MENU);
    CHECK(!model(core)->overlay.active);
    test_env_free(env);

    env = test_env_new();
    core = start_with_movies(env, 5);
    press(core, BS_ACTION_LEFT);
    CHECK(model(core)->rail.focused);
    press(core, BS_ACTION_MENU);
    CHECK(!model(core)->overlay.active);
    CHECK(model(core)->rail.focused);
    test_env_free(env);
}

static void test_the_exit_confirm_is_an_overlay_over_the_section(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 5);
    press(core, BS_ACTION_BACK); /* to the rail */
    press(core, BS_ACTION_BACK); /* Exit bigscreen? */
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_exit_confirm);
    CHECK(m->overlay.active);
    CHECK_STR(m->overlay.title, "Exit bigscreen?");
    CHECK(bs_model_find_section(m, BS_SECTION_GRID) != NULL); /* the section beneath */
    CHECK_INT(m->focus.item, -1);
    CHECK(!m->rail.expanded);
    press(core, BS_ACTION_MENU); /* no Menu over an overlay */
    CHECK_INT(top_kind(core), BS_SCREEN_exit_confirm);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests are about Movies */
    RUN(test_select_on_a_poster_opens_its_movie_page);
    RUN(test_the_information_area_has_the_movies_details_and_art);
    RUN(test_the_information_area_has_the_files_media_facts);
    RUN(test_rating_falls_back_to_tmdb_and_missing_details_are_empty);
    RUN(test_an_unstarted_movie_offers_play_with_focus_on_it);
    RUN(test_a_resume_point_offers_resume_and_play_from_start);
    RUN(test_a_short_resume_point_reads_minutes_and_seconds);
    RUN(test_a_watched_movie_offers_play_and_mark_unwatched);
    RUN(test_buttons_move_left_and_right_without_wrapping);
    RUN(test_back_returns_to_the_grid_on_the_same_poster);
    RUN(test_menu_on_a_poster_opens_the_overlay_for_that_movie);
    RUN(test_the_menu_offers_unwatched_and_play_from_start_by_watch_state);
    RUN(test_back_closes_the_menu_with_focus_on_the_same_poster);
    RUN(test_the_overlay_has_the_focus_while_it_is_up);
    RUN(test_menu_again_closes_the_menu);
    RUN(test_mark_watched_from_the_menu_ticks_the_poster_at_once);
    RUN(test_mark_watched_clears_the_resume_point);
    RUN(test_mark_unwatched_clears_watched_and_the_resume_point);
    RUN(test_the_bar_uses_the_runtime_when_playback_never_measured_a_duration);
    RUN(test_menu_on_the_page_is_for_the_movie_and_back_keeps_the_page);
    RUN(test_marking_from_the_page_menu_updates_the_page_and_the_grid);
    RUN(test_the_mark_button_flips_and_keeps_focus);
    RUN(test_menu_does_nothing_on_the_rail_or_an_empty_grid);
    RUN(test_the_exit_confirm_is_an_overlay_over_the_section);
    return test_report();
}
