/* Background sync (ticket 17): the schedules (quick check every 15 min
 * escalating to a light sync, the daily full sweep and the one at startup,
 * Refresh catalog), the first launch ("Getting your library…" and its
 * failed variant), focus stability across syncs (same item, else the
 * nearest; no reorder of the row focus is in), Titles removed and re-added
 * in session (an open page stays with "No longer in the Library"), syncs
 * waiting while a film is on, and deleting the cache.
 *
 * Driven through the fake Clock, the fake Sonarr/Radarr (requests are
 * counted by URL, as the sources would see them) and Actions; checked on
 * the Screen Model, the fake Artwork port and state.db. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/timefmt.h"
#include "core/tunables.h"
#include "harness.h"
#include "series_helpers.h"

#define NOW 1794182400000LL /* the fake Clock's wall time at start, 2026-11-09T00:00:00Z */
#define MIN_MS 60000LL
#define QUICK (15 * MIN_MS)
#define HOUR_MS (60 * MIN_MS)
#define DAY_MS (24 * HOUR_MS)

#define RADARR_HISTORY "http://radarr.test:7878/api/v3/history/since"
#define SONARR_HISTORY "http://sonarr.test:8989/api/v3/history/since"
#define IMPORTED "[{\"eventType\":\"downloadFolderImported\",\"date\":\"2026-11-09T00:05:00Z\"}]"
#define DELETED "[{\"eventType\":\"movieFileDeleted\",\"date\":\"2026-11-09T00:20:00Z\"}]"
#define NAMES_SERIES_1 "[{\"eventType\":\"downloadFolderImported\",\"seriesId\":1,\"date\":\"2026-11-09T00:05:00Z\"}]"
#define NAMES_SERIES_2 "[{\"eventType\":\"downloadFolderImported\",\"seriesId\":2,\"date\":\"2026-11-09T00:05:00Z\"}]"
#define GRABS                                                                                                      \
    "[{\"eventType\":\"grabbed\",\"date\":\"2026-11-09T00:05:00Z\"},"                                             \
    "{\"eventType\":\"downloadFailed\",\"date\":\"2026-11-09T00:06:00Z\"}]"

/* ---- Driving it ------------------------------------------------------------ */

static void advance(test_env *env, int64_t ms)
{
    fake_clock_advance(&env->clock, ms);
    bs_core_tick(env->core);
}

/* ISO 8601 for `days` before the start, from a small pool. */
static const char *days_ago(double days)
{
    static char pool[64][32];
    static size_t next;
    char *out = pool[next++ % 64];
    struct tm tm;
    bs_gmtime((NOW - (int64_t)(days * DAY_MS)) / 1000, &tm);
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return out;
}

static fake_movie movie(long long id, const char *title, double added_days_ago)
{
    return (fake_movie){.id = id, .tmdb = 600 + id, .title = title, .year = 2020, .file = "/movies/x.mkv",
                        .date_added = days_ago(added_days_ago)};
}

/* What both sources' history/since answer from now on. */
static void history(test_env *env, const char *radarr, const char *sonarr)
{
    fake_http_respond(&env->http, RADARR_HISTORY "*", 200, radarr);
    fake_http_respond(&env->http, SONARR_HISTORY "*", 200, sonarr);
}

/* An import the sources dated a minute before the next quick check, as a
 * history/since answer. Each is newer than the last: a record the check
 * has seen already is not news. */
static const char *imported_before_next_check(test_env *env)
{
    static char pool[16][96];
    static size_t next;
    char *out = pool[next++ % 16];
    char date[32];
    bs_format_iso8601(env->clock.wall_ms + QUICK - MIN_MS, date, sizeof date);
    snprintf(out, 96, "[{\"eventType\":\"downloadFolderImported\",\"date\":\"%s\"}]", date);
    return out;
}

/* The next quick check, finding news on Radarr (and on Sonarr when
 * `sonarr_news`): each escalates to a light sync of its source. */
static void quick_check_with_news(test_env *env, bool sonarr_news)
{
    const char *imported = imported_before_next_check(env);
    history(env, imported, sonarr_news ? imported : "[]");
    advance(env, QUICK);
    history(env, "[]", "[]");
}

/* The active Notice's sentence for `key`, or NULL. */
static const char *notice(bs_core *core, const char *key)
{
    const bs_model_notices *n = &model(core)->notices;
    for (size_t i = 0; i < n->count; i++)
        if (strcmp(n->items[i].key, key) == 0)
            return n->items[i].sentence;
    return NULL;
}

static size_t calls(test_env *env, const char *prefix) { return fake_http_calls_to(&env->http, prefix); }

/* The most recent request starting with `prefix`, or NULL. */
static const char *last_call(test_env *env, const char *prefix)
{
    for (size_t i = env->http.call_count; i-- > 0;)
        if (strncmp(env->http.calls[i].url, prefix, strlen(prefix)) == 0)
            return env->http.calls[i].url;
    return NULL;
}

static const char *top_line(bs_core *core, size_t i)
{
    const bs_model_section *s = bs_model_find_section(model(core), BS_SECTION_ROW);
    return s && i < s->item_count ? s->items[i].lines[0] : NULL;
}

/* A Home row by its heading, or NULL. */
static const bs_model_section *home_row(bs_core *core, const char *title)
{
    const bs_screen_model *m = model(core);
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].kind == BS_SECTION_ROW && m->sections[i].title && strcmp(m->sections[i].title, title) == 0)
            return &m->sections[i];
    return NULL;
}

static bool focus_in(bs_core *core, const char *row_title)
{
    const bs_screen_model *m = model(core);
    return m->focus.section >= 0 && m->sections[m->focus.section].title &&
           strcmp(m->sections[m->focus.section].title, row_title) == 0;
}

#define MOVIES_ROW "Recently Added Movies"
#define EPISODES_ROW "Recently Added Episodes"

/* A Series of `count` Season 1 Episodes with files added `days` ago. */
static fake_episode ep_pool[256];
static size_t ep_used;
static fake_series series(long long id, long long tvdb, const char *title, int count, double days)
{
    fake_episode *eps = &ep_pool[ep_used];
    ep_used += (size_t)count;
    for (int i = 0; i < count; i++)
        eps[i] = (fake_episode){1, i + 1, tvdb * 100 + i + 1, NULL, "2025-01-01T02:00:00Z", tvdb * 100 + i + 1,
                                days_ago(days), 45};
    return (fake_series){.id = id, .tvdb = tvdb, .title = title, .year = 2025, .episodes = eps,
                         .episode_count = (size_t)count};
}

/* Movies C, B, A arrived 4, 3 and 2 days ago, so Recently Added Movies
 * reads A | B | C; one Series' Episodes sit in the row above. */
static fake_movie abc[3];
static fake_series one_series[1];
static bs_core *start_home(test_env *env)
{
    abc[0] = movie(1, "A", 2);
    abc[1] = movie(2, "B", 3);
    abc[2] = movie(3, "C", 4);
    one_series[0] = series(1, 81, "Show", 2, 1);
    fake_radarr_serve_movies(&env->http, abc, 3);
    fake_sonarr_serve(&env->http, one_series, 1);
    history(env, "[]", "[]");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* ---- Schedules -------------------------------------------------------------- */

static void test_a_quick_check_asks_both_sources_for_history_every_15_minutes(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    CHECK_INT(calls(env, RADARR_HISTORY), 0);
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms + QUICK);
    advance(env, QUICK - 1);
    CHECK_INT(calls(env, RADARR_HISTORY), 0);
    advance(env, 1);
    CHECK_INT(calls(env, RADARR_HISTORY), 1);
    CHECK_INT(calls(env, SONARR_HISTORY), 1);
    /* Since the startup sync began, less a minute for clock skew. */
    CHECK_STR(last_call(env, RADARR_HISTORY), RADARR_HISTORY "?date=2026-11-08T23:59:00Z");
    CHECK_STR(last_call(env, SONARR_HISTORY), SONARR_HISTORY "?date=2026-11-08T23:59:00Z");
    for (size_t i = 0; i < env->http.call_count; i++)
        if (strncmp(env->http.calls[i].url, SONARR_HISTORY, strlen(SONARR_HISTORY)) == 0)
            CHECK_STR(env->http.calls[i].api_key, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
    /* Nothing new: no sync. */
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 1);
    /* The next one asks from the last good check. */
    advance(env, QUICK);
    CHECK_INT(calls(env, RADARR_HISTORY), 2);
    CHECK_STR(last_call(env, RADARR_HISTORY), RADARR_HISTORY "?date=2026-11-09T00:14:00Z");
    test_env_free(env);
}

static void test_anything_new_in_history_escalates_to_a_light_sync_of_that_source(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    fake_movie more[] = {abc[0], abc[1], abc[2], movie(4, "D", 0)};
    fake_radarr_serve_movies(&env->http, more, 4);
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 1); /* Sonarr had nothing: the sources are independent */
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(grid_item(core, "tmdb:604") != NULL);
    /* Its art is asked for. */
    CHECK(fake_artwork_count(&env->artwork, "request poster radarr:4:") == 1);
    test_env_free(env);
}

static void test_grabs_and_failed_downloads_do_not_escalate(void)
{
    test_env *env = test_env_new();
    start_home(env);
    history(env, GRABS, GRABS);
    advance(env, QUICK);
    CHECK_INT(calls(env, RADARR_HISTORY), 1);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 1);
    /* A deletion does. */
    history(env, DELETED, "[]");
    advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    test_env_free(env);
}

static void test_a_due_check_with_no_http_start_ends_as_failed_and_the_schedule_moves_on(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    env->http.port.start = NULL; /* a port with no network */
    advance(env, QUICK);
    CHECK_INT(calls(env, RADARR_HISTORY), 0);
    /* Not due again at once: the deadline is a whole interval away. */
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms + QUICK);
    test_env_free(env);
}

static void test_a_check_is_also_due_when_the_wall_clock_is_an_interval_past_the_last_one(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    /* The machine slept for an hour: the monotonic clock didn't move. */
    env->clock.wall_ms += HOUR_MS;
    bs_core_tick(core);
    CHECK_INT(calls(env, RADARR_HISTORY), 1);
    CHECK_INT(calls(env, SONARR_HISTORY), 1);
    /* A wall clock set backwards makes nothing due. */
    env->clock.wall_ms -= 2 * HOUR_MS;
    bs_core_tick(core);
    CHECK_INT(calls(env, RADARR_HISTORY), 1);
    test_env_free(env);
}

static void test_the_next_since_comes_from_the_sources_clock(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    (void)core;
    /* The sources' clock is ten minutes behind this machine's: an import
     * they dated 00:07 happens at 00:17 here, after the check at 00:15. */
    const char *import = "[{\"eventType\":\"downloadFolderImported\",\"date\":\"2026-11-09T00:07:00Z\"}]";
    history(env, import, "[]");
    advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2); /* it is news: a light sync */
    history(env, "[]", "[]");
    advance(env, QUICK);
    /* Less the overlap from the record's date, not from this machine's 00:15. */
    CHECK_STR(last_call(env, RADARR_HISTORY), RADARR_HISTORY "?date=2026-11-09T00:06:00Z");
    /* That record comes back inside the overlap: it is not news again. */
    history(env, import, "[]");
    advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    test_env_free(env);
}

static void test_a_failure_is_retried_at_the_next_scheduled_check(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    /* The quick check itself fails: one Notice; the next check asks the
     * same history again. */
    fake_http_fail(&env->http, RADARR_HISTORY "*", BS_HTTP_CONNECT_FAILED);
    advance(env, QUICK);
    CHECK(notice(core, "source:radarr") != NULL);
    history(env, "[]", "[]");
    advance(env, QUICK);
    CHECK_STR(last_call(env, RADARR_HISTORY), RADARR_HISTORY "?date=2026-11-08T23:59:00Z");
    CHECK(notice(core, "source:radarr") == NULL);
    /* The escalated light sync fails: the next scheduled check is a light
     * sync, without asking history. */
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 503, "busy");
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK(notice(core, "source:radarr") != NULL);
    size_t asked = calls(env, RADARR_HISTORY);
    fake_radarr_serve_movies(&env->http, abc, 3);
    advance(env, QUICK - 1);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    advance(env, 1);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    CHECK_INT(calls(env, RADARR_HISTORY), asked);
    CHECK(notice(core, "source:radarr") == NULL);
    /* Sonarr went on as usual meanwhile. */
    CHECK_INT(calls(env, SONARR_HISTORY), 4);
    test_env_free(env);
}

static void test_a_full_sweep_runs_at_first_startup_and_then_daily(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    fake_sonarr_serve(&env->http, two, 2);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    history(env, "[]", "[]");
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    /* A light sync (a quick check with news) asks again only for Series
     * whose statistics changed or that history names: Series 1. */
    char *u1 = fake_sonarr_episodes_url(1), *u2 = fake_sonarr_episodes_url(2);
    history(env, IMPORTED, NAMES_SERIES_1);
    advance(env, QUICK);
    history(env, "[]", "[]");
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 3);
    CHECK_INT(calls(env, u1), 2);
    CHECK_INT(calls(env, u2), 1);
    /* 24 hours after the last sweep, every Series' Episodes again. */
    for (int i = 0; i < 94; i++)
        advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 3);
    advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 3);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 5);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3); /* Radarr's sweep is its one /movie call */
    free(u1);
    free(u2);
    test_env_free(env);
}

static void test_startup_sweeps_only_when_the_last_sweep_is_older_than_the_interval(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    fake_sonarr_serve(&env->http, two, 2);
    history(env, "[]", "[]");
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    /* Back after 23 hours: a light sync, nothing re-fetched. */
    test_env_stop(env);
    fake_clock_advance(&env->clock, 23 * HOUR_MS);
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    /* It sweeps when 24 hours have passed since that sweep, while running. */
    advance(env, HOUR_MS);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 4);
    /* Back after 25 hours: the startup sync is a sweep. */
    test_env_stop(env);
    fake_clock_advance(&env->clock, 25 * HOUR_MS);
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 6);
    test_env_free(env);
}

/* Two Series swept at start-up; at the daily sweep Series 1's Episode
 * fetch fails, then Sonarr serves it again. Returns Series 1's URL. */
static fake_series swept[2];
static char *sweep_losing_series_1(test_env *env)
{
    swept[0] = series(1, 81, "One", 1, 50);
    swept[1] = series(2, 82, "Two", 1, 50);
    fake_sonarr_serve(&env->http, swept, 2);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    history(env, "[]", "[]");
    test_env_start(env);
    bs_core_tick(env->core);
    char *u1 = fake_sonarr_episodes_url(1);
    CHECK_INT(calls(env, u1), 1);
    fake_http_fail(&env->http, u1, BS_HTTP_TIMEOUT);
    for (int i = 0; i < 96; i++)
        advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 4); /* the sweep asked for both */
    CHECK_INT(calls(env, u1), 2);
    fake_sonarr_serve(&env->http, swept, 2);
    return u1;
}

static void test_a_fetch_that_failed_in_a_full_sweep_is_asked_again_at_the_next_check(void)
{
    test_env *env = test_env_new();
    char *u1 = sweep_losing_series_1(env);
    size_t asked = calls(env, SONARR_HISTORY);
    /* The next check is a light sync (no history asked), and it fetches
     * Series 1 though its statistics didn't move; Series 2 not. */
    advance(env, QUICK);
    CHECK_INT(calls(env, SONARR_HISTORY), asked);
    CHECK_INT(calls(env, u1), 3);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 5);
    /* Then back to quick checks, and Series 1 isn't asked again. */
    advance(env, QUICK);
    CHECK_INT(calls(env, SONARR_HISTORY), asked + 1);
    CHECK_INT(calls(env, u1), 3);
    free(u1);
    test_env_free(env);
}

static void test_a_restart_after_a_partial_sweep_fetches_the_failed_series_at_start_up(void)
{
    test_env *env = test_env_new();
    char *u1 = sweep_losing_series_1(env);
    char *u2 = fake_sonarr_episodes_url(2);
    /* The sweep is on record (a light sync at start-up), and the Series it
     * missed is still marked: only that one is fetched. */
    test_env_stop(env);
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 3);
    CHECK_INT(calls(env, u1), 3);
    CHECK_INT(calls(env, u2), 2);
    free(u1);
    free(u2);
    test_env_free(env);
}

/* ---- An unchanged /movie reply (CD-7) ------------------------------------------- */

static int64_t last_seen_without_file_of(test_env *env, const char *key)
{
    return state_int(env, "SELECT last_seen_without_file_ms FROM movie_arrival WHERE key = ?1", key);
}

/* A Movie without a file is written at every sighting, so its
 * last_seen_without_file_ms is the one outside sign of a commit. */
static void test_an_unchanged_movie_reply_is_not_committed_again(void)
{
    test_env *env = test_env_new();
    fake_movie wanted[] = {{.id = 1, .tmdb = 601, .title = "A", .year = 2020}};
    fake_radarr_serve_movies(&env->http, wanted, 1);
    fake_sonarr_serve(&env->http, NULL, 0);
    history(env, "[]", "[]");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    int64_t t0 = env->clock.wall_ms;
    CHECK_INT(last_seen_without_file_of(env, "tmdb:601"), t0);
    /* A light sync on the same body: nothing parsed or committed. */
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(last_seen_without_file_of(env, "tmdb:601"), t0);
    /* A full sweep never takes the shortcut. */
    CHECK(menu_choose(core, "Refresh catalog"));
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    CHECK_INT(last_seen_without_file_of(env, "tmdb:601"), env->clock.wall_ms);
    CHECK(env->clock.wall_ms > t0);
    test_env_free(env);
}

/* ---- What history names (CD-1) ------------------------------------------------ */

/* The path catalog.db has for an Episode file, or NULL. */
static char *file_path_of(test_env *env, long long file_id)
{
    sqlite3 *db = open_db(bs_dirs_catalog_db(&env->dirs), SQLITE_OPEN_READONLY);
    char *out = NULL;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "SELECT path FROM episode_file WHERE sonarr_id = ?1", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, file_id);
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_text(st, 0))
            out = bs_xstrdup((const char *)sqlite3_column_text(st, 0));
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

/* Serves `shows` from Sonarr and no Movies, and lets the start-up sweep run. */
static void start_with(test_env *env, const fake_series *shows, size_t count)
{
    fake_sonarr_serve(&env->http, shows, count);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    history(env, "[]", "[]");
    test_env_start(env);
    bs_core_tick(env->core);
}

/* The next quick check, with Sonarr's history answering `sonarr`. */
static void sonarr_quick_check(test_env *env, const char *sonarr)
{
    history(env, "[]", sonarr);
    advance(env, QUICK);
    history(env, "[]", "[]");
}

static void test_a_renamed_episode_file_has_its_new_path_after_the_next_quick_check(void)
{
    test_env *env = test_env_new();
    const fake_episode eps[] = {{1, 1, 8101, "Pilot", "2025-01-01T02:00:00Z", 11, NULL, 45}};
    const char *paths[] = {"/tv/Show/S01E01 - TBA.mkv"};
    fake_series show[] = {
        {.id = 1, .tvdb = 81, .title = "Show", .year = 2025, .episodes = eps, .episode_count = 1, .file_paths = paths}};
    start_with(env, show, 1);
    char *before = file_path_of(env, 11);
    CHECK_STR(before, "/tv/Show/S01E01 - TBA.mkv");
    /* Sonarr renames the file: the statistics don't move. */
    paths[0] = "/tv/Show/S01E01 - Pilot.mkv";
    fake_sonarr_serve(&env->http, show, 1);
    sonarr_quick_check(env,
                       "[{\"eventType\":\"episodeFileRenamed\",\"seriesId\":1,\"date\":\"2026-11-09T00:05:00Z\"}]");
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    char *after = file_path_of(env, 11);
    CHECK_STR(after, "/tv/Show/S01E01 - Pilot.mkv");
    free(before);
    free(after);
    test_env_free(env);
}

/* The want-Series mark for a rename fails once: the quick check still
 * moves past the record, so the next check is a full sweep, which fetches
 * every Series' Episodes (Codex R2D2, ticket 201). */
static void test_a_rename_whose_series_mark_failed_is_fetched_by_a_full_sweep(void)
{
    test_env *env = test_env_new();
    const fake_episode eps[] = {{1, 1, 8101, "Pilot", "2025-01-01T02:00:00Z", 11, NULL, 45}};
    const char *paths[] = {"/tv/Show/S01E01 - TBA.mkv"};
    fake_series show[] = {
        {.id = 1, .tvdb = 81, .title = "Show", .year = 2025, .episodes = eps, .episode_count = 1, .file_paths = paths}};
    start_with(env, show, 1);
    paths[0] = "/tv/Show/S01E01 - Pilot.mkv";
    fake_sonarr_serve(&env->http, show, 1);
    sqlite3 *db = bs_core_library_db(env->core);
    CHECK(sqlite3_exec(db,
                       "CREATE TEMP TRIGGER refuse_want BEFORE UPDATE ON main.series WHEN NEW.stats IS NULL"
                       " BEGIN SELECT RAISE(FAIL, 'refused by the test'); END",
                       NULL, NULL, NULL) == SQLITE_OK);
    sonarr_quick_check(env,
                       "[{\"eventType\":\"episodeFileRenamed\",\"seriesId\":1,\"date\":\"2026-11-09T00:05:00Z\"}]");
    CHECK(sqlite3_exec(db, "DROP TRIGGER temp.refuse_want", NULL, NULL, NULL) == SQLITE_OK);
    advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    char *after = file_path_of(env, 11);
    CHECK_STR(after, "/tv/Show/S01E01 - Pilot.mkv");
    free(after);
    test_env_free(env);
}

static void test_history_fetches_only_the_series_it_names(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    start_with(env, two, 2);
    char *u1 = fake_sonarr_episodes_url(1), *u2 = fake_sonarr_episodes_url(2);
    sonarr_quick_check(env, NAMES_SERIES_2);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(calls(env, u1), 1);
    CHECK_INT(calls(env, u2), 2);
    free(u1);
    free(u2);
    test_env_free(env);
}

static void test_a_series_moved_to_another_folder_is_fetched_at_the_next_light_sync(void)
{
    test_env *env = test_env_new();
    const fake_episode eps[] = {{1, 1, 8101, "Pilot", "2025-01-01T02:00:00Z", 11, NULL, 45},
                                {1, 2, 8102, "Second", "2025-01-08T02:00:00Z", 12, NULL, 45}};
    fake_series show[] = {{.id = 1, .tvdb = 81, .title = "Show", .year = 2025, .episodes = eps, .episode_count = 2}};
    start_with(env, show, 1);
    char *before = file_path_of(env, 12);
    CHECK_STR(before, "/tv/Show/S01E02.mkv");
    /* The Series moves to another disk; history names no Series. */
    const char *moved[] = {"/tv2/Show/S01E01.mkv", "/tv2/Show/S01E02.mkv"};
    show[0].path = "/tv2/Show";
    show[0].file_paths = moved;
    fake_sonarr_serve(&env->http, show, 1);
    sonarr_quick_check(env, IMPORTED);
    char *u1 = fake_sonarr_episodes_url(1);
    CHECK_INT(calls(env, u1), 2);
    char *after = file_path_of(env, 12);
    CHECK_STR(after, "/tv2/Show/S01E02.mkv");
    free(u1);
    free(before);
    free(after);
    test_env_free(env);
}

static void test_a_record_without_a_series_id_escalates_and_names_nothing(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    start_with(env, two, 2);
    sonarr_quick_check(env, IMPORTED);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    test_env_free(env);
}

static void test_a_named_series_is_still_fetched_after_a_restart(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    start_with(env, two, 2);
    char *u1 = fake_sonarr_episodes_url(1), *u2 = fake_sonarr_episodes_url(2);
    /* History names Series 1, and the light sync it asks for fails. */
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    sonarr_quick_check(env, NAMES_SERIES_1);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(calls(env, u1), 1);
    /* bigscreen is closed before the next check; the start-up light sync
     * fetches Series 1, and only Series 1. */
    test_env_stop(env);
    fake_sonarr_serve(&env->http, two, 2);
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 3);
    CHECK_INT(calls(env, u1), 2);
    CHECK_INT(calls(env, u2), 1);
    free(u1);
    free(u2);
    test_env_free(env);
}

static void test_a_retry_light_sync_does_not_skip_history(void)
{
    test_env *env = test_env_new();
    start_home(env);
    /* The 00:15 quick checks find news; both light syncs they ask for
     * fail. Radarr dates its record 00:07 (its clock is behind this
     * machine's); Sonarr's record has no date, so until Sonarr dates one
     * this machine's clock stands in. */
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 503, "busy");
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    history(env, "[{\"eventType\":\"downloadFolderImported\",\"date\":\"2026-11-09T00:07:00Z\"}]",
            "[{\"eventType\":\"downloadFolderImported\"}]");
    advance(env, QUICK);
    history(env, "[]", "[]");
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    /* 00:30: the retry light syncs, in place of quick checks, succeed. */
    fake_radarr_serve_movies(&env->http, abc, 3);
    fake_sonarr_serve(&env->http, one_series, 1);
    advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 3);
    CHECK_INT(calls(env, RADARR_HISTORY), 1);
    /* 00:45: history from the 00:15 check's window, not from the retry's
     * 00:30: Radarr's record less a minute, and the 00:15 check less a
     * minute for Sonarr. */
    advance(env, QUICK);
    CHECK_STR(last_call(env, RADARR_HISTORY), RADARR_HISTORY "?date=2026-11-09T00:06:00Z");
    CHECK_STR(last_call(env, SONARR_HISTORY), SONARR_HISTORY "?date=2026-11-09T00:14:00Z");
    test_env_free(env);
}

/* A rename made while bigscreen was closed is in no history it asks for
 * unless the first quick check after the restart asks from before it. */
static void test_history_is_asked_from_before_the_restart(void)
{
    test_env *env = test_env_new();
    start_home(env);
    /* 00:15: Radarr dates its record 00:07 (and the light sync it asks for
     * runs); Sonarr has nothing, so this machine's 00:15 stands in. */
    history(env, "[{\"eventType\":\"downloadFolderImported\",\"date\":\"2026-11-09T00:07:00Z\"}]", "[]");
    advance(env, QUICK);
    history(env, "[]", "[]");
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    /* Closed for two hours: the start-up check is a light sync, and the
     * first quick check after it asks from before the restart. */
    test_env_stop(env);
    fake_clock_advance(&env->clock, 2 * HOUR_MS);
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    CHECK_INT(calls(env, RADARR_HISTORY), 1);
    advance(env, QUICK);
    CHECK_INT(calls(env, RADARR_HISTORY), 2);
    CHECK_STR(last_call(env, RADARR_HISTORY), RADARR_HISTORY "?date=2026-11-09T00:06:00Z");
    CHECK_STR(last_call(env, SONARR_HISTORY), SONARR_HISTORY "?date=2026-11-09T00:14:00Z");
    test_env_free(env);
}

static void test_the_intervals_come_from_the_config(void)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("quick_check_interval = \"5m\"\nfull_sweep_interval = \"2h\"\n%s", test_minimal_config);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    fake_sonarr_serve(&env->http, two, 2);
    history(env, "[]", "[]");
    test_env_start(env);
    bs_core_tick(env->core);
    advance(env, 5 * MIN_MS);
    CHECK_INT(calls(env, SONARR_HISTORY), 1);
    for (int i = 0; i < 23; i++)
        advance(env, 5 * MIN_MS);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 4);
    test_env_free(env);
}

static void test_refresh_catalog_on_home_runs_a_full_sweep_now(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 1);
    CHECK(menu_choose(core, "Refresh catalog"));
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2); /* every Series, though nothing changed */
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    /* Not offered elsewhere. */
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(!menu_choose(core, "Refresh catalog"));
    test_env_free(env);
}

static void test_refresh_catalog_is_offered_on_an_empty_home_too(void)
{
    test_env *env = test_env_new();
    history(env, "[]", "[]");
    bs_core *core = test_env_start(env); /* Sonarr answers with nothing; Radarr 404s */
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(model(core)->rail.focused);
    fake_radarr_serve_movies(&env->http, abc, 0);
    CHECK(menu_choose(core, "Refresh catalog"));
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK(notice(core, "source:radarr") == NULL);
    test_env_free(env);
}

static void test_refresh_catalog_during_a_check_sweeps_when_it_ends(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    env->http.hold = true;
    advance(env, QUICK); /* the quick checks are out */
    CHECK(menu_choose(core, "Refresh catalog"));
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1);
    CHECK(fake_http_release_one(&env->http, RADARR_HISTORY));
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    /* A second Refresh catalog while the sweep is out adds nothing. */
    CHECK(menu_choose(core, "Refresh catalog"));
    while (fake_http_release(&env->http))
        ;
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    test_env_free(env);
}

/* ---- First launch ------------------------------------------------------------ */

static void test_a_first_launch_shows_getting_your_library_until_movies_and_the_series_list_are_in(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {movie(1, "A", 2)};
    fake_series shows[] = {series(1, 81, "Show", 2, 1)};
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_sonarr_serve(&env->http, shows, 1);
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    CHECK_STR(top_line(core, 0), "Getting your library…");
    CHECK(bs_model_find_section(model(core), BS_SECTION_BUTTONS) == NULL);
    bs_core_tick(core);
    CHECK(fake_http_release_one(&env->http, FAKE_RADARR_MOVIES_URL));
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait); /* the Series list isn't in yet */
    CHECK(fake_http_release_one(&env->http, FAKE_SONARR_SERIES_URL));
    /* Home, while the Episodes are still coming. */
    CHECK_INT(fake_http_held_to(&env->http, FAKE_SONARR_EPISODES_URL), 1);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(model(core)->screen_count, 1);
    CHECK(home_row(core, MOVIES_ROW) != NULL);
    CHECK(home_row(core, EPISODES_ROW) == NULL);
    CHECK(focus_in(core, MOVIES_ROW));
    CHECK(fake_http_release_one(&env->http, FAKE_SONARR_EPISODES_URL));
    CHECK(home_row(core, EPISODES_ROW) != NULL);
    CHECK(focus_in(core, MOVIES_ROW)); /* the new row above didn't take focus */
    test_env_free(env);
}

static void test_a_first_launch_with_only_series_waits_for_their_episodes(void)
{
    test_env *env = test_env_new();
    fake_series shows[] = {series(1, 81, "Show", 2, 1)};
    fake_radarr_serve_movies(&env->http, NULL, 0);
    fake_sonarr_serve(&env->http, shows, 1);
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK(fake_http_release_one(&env->http, FAKE_RADARR_MOVIES_URL));
    CHECK(fake_http_release_one(&env->http, FAKE_SONARR_SERIES_URL));
    /* Home now would say "Nothing to watch yet". */
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    CHECK(fake_http_release_one(&env->http, FAKE_SONARR_EPISODES_URL));
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(focus_in(core, EPISODES_ROW));
    test_env_free(env);
}

static void test_a_first_launch_with_one_source_down_shows_home_with_the_other_half(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {movie(1, "A", 2)};
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(home_row(core, MOVIES_ROW) != NULL);
    CHECK(notice(core, "source:sonarr") != NULL);
    test_env_free(env);
}

static void test_a_first_launch_with_neither_source_becomes_the_error_variant_and_retries_every_30_seconds(void)
{
    test_env *env = test_env_new();
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_TIMEOUT);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    CHECK_STR(top_line(core, 0), "bigscreen can't get your library: neither Sonarr nor Radarr answered.");
    CHECK_STR(top_line(core, 1),
              "Can't reach Radarr at http://radarr.test:7878 (connection refused). Check radarr.url and that Radarr is "
              "running.");
    CHECK_STR(top_line(core, 2),
              "Sonarr at http://sonarr.test:8989 didn't answer within 120 seconds. Check sonarr.url and that Sonarr is "
              "running.");
    CHECK_STR(top_line(core, 3), "bigscreen tries again every 30 seconds.");
    const bs_model_section *buttons = bs_model_find_section(model(core), BS_SECTION_BUTTONS);
    CHECK(buttons && buttons->item_count == 2);
    CHECK_LABELS(buttons, "Try again | Quit");
    CHECK_STR(focused_line(core), "Try again");
    /* Every 30 s it asks both again. */
    advance(env, 29999);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1);
    advance(env, 1);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    CHECK(bs_model_find_section(model(core), BS_SECTION_BUTTONS) != NULL);
    /* Radarr comes up: Home with its half. */
    fake_movie movies[] = {movie(1, "A", 2)};
    fake_radarr_serve_movies(&env->http, movies, 1);
    advance(env, 30000);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(home_row(core, MOVIES_ROW) != NULL);
    CHECK(notice(core, "source:sonarr") != NULL);
    /* No more 30 s retries; Sonarr waits for its quick check. */
    advance(env, 30000);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 3);
    test_env_free(env);
}

static void test_the_error_variant_has_try_again_and_quit(void)
{
    test_env *env = test_env_new();
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_SELECT);
    CHECK(model(core)->retry_requested); /* re-runs startup, reading the config again */
    CHECK(!model(core)->quit_requested);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "Quit");
    press(core, BS_ACTION_SELECT);
    CHECK(model(core)->quit_requested);
    test_env_free(env);
}

static void test_back_while_getting_the_library_asks_to_exit(void)
{
    test_env *env = test_env_new();
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_LEFT); /* nothing else applies: no rail, no Menu */
    CHECK(!model(core)->rail.focused);
    CHECK(!model(core)->overlay.active);
    press(core, BS_ACTION_BACK);
    CHECK(model(core)->overlay.active);
    CHECK_INT(model(core)->overlay.kind, BS_SCREEN_exit_confirm);
    /* The library comes in under it: Home takes its place, the question stays. */
    fake_http_release(&env->http);
    CHECK_INT(model(core)->overlay.kind, BS_SCREEN_exit_confirm);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    test_env_free(env);
}

/* "/" has no rail to open Search from here (D-stalls section 7): leaving the
 * root would leave first launch waiting for ever, with Home never shown. */
static void test_slash_while_getting_the_library_does_not_leave_it(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {movie(1, "A", 2)};
    fake_series shows[] = {series(1, 81, "Show", 2, 1)};
    fake_radarr_serve_movies(&env->http, movies, 1);
    fake_sonarr_serve(&env->http, shows, 1);
    env->http.hold = true;
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_SEARCH);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    CHECK_INT(model(core)->screen_count, 1);
    CHECK(!model(core)->rail.present);
    fake_http_release(&env->http);
    CHECK_INT(top_kind(core), BS_SCREEN_home); /* the library came in: Home as usual */
    test_env_free(env);

    /* The error variant too. */
    env = test_env_new();
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    core = test_env_start(env);
    bs_core_tick(core);
    press(core, BS_ACTION_SEARCH);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait);
    CHECK(bs_model_find_section(model(core), BS_SECTION_BUTTONS) != NULL);
    test_env_free(env);
}

static void test_a_later_launch_shows_home_at_once_even_with_both_sources_down(void)
{
    test_env *env = test_env_new();
    start_home(env);
    test_env_stop(env);
    fake_http_fail(&env->http, FAKE_RADARR_MOVIES_URL, BS_HTTP_CONNECT_FAILED);
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    bs_core *core = test_env_start(env);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(home_row(core, MOVIES_ROW) != NULL);
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(home_row(core, MOVIES_ROW) != NULL);
    test_env_free(env);
}

static void remove_file(char *path)
{
    remove(path);
    char *wal = bs_xasprintf("%s-wal", path), *shm = bs_xasprintf("%s-shm", path);
    remove(wal);
    remove(shm);
    free(wal);
    free(shm);
    free(path);
}

static void test_deleting_the_cache_costs_only_a_refetch_and_keeps_state_db(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(menu_choose(core, "Mark watched")); /* the first poster, A */
    CHECK_INT(watched_of(env, "tmdb:601"), 1);
    test_env_stop(env);
    remove_file(bs_dirs_catalog_db(&env->dirs));
    fake_artwork_reset(&env->artwork);
    core = test_env_start(env);
    CHECK_INT(top_kind(core), BS_SCREEN_library_wait); /* nothing to draw Home from */
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2); /* every Series fetched again */
    CHECK(fake_artwork_count(&env->artwork, "request poster radarr:1:") == 1);
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(grid_item(core, "tmdb:601") && grid_item(core, "tmdb:601")->watched);
    CHECK_INT(watched_of(env, "tmdb:601"), 1);
    test_env_free(env);
}

/* ---- Focus stability ----------------------------------------------------------- */

static void test_a_sync_never_reorders_the_home_row_focus_is_in(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_RIGHT);
    CHECK(focus_in(core, MOVIES_ROW));
    CHECK_STR(focused_line(core), "B");
    /* D arrives, the newest: its place is first, but focus is in the row. */
    fake_movie more[] = {abc[0], abc[1], abc[2], movie(4, "D", 0)};
    fake_radarr_serve_movies(&env->http, more, 4);
    quick_check_with_news(env, false);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "A | B | C | D");
    CHECK_STR(focused_line(core), "B");
    /* Focus leaves the row: it takes its real order. */
    press(core, BS_ACTION_UP);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "D | A | B | C");
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_line(core), "B"); /* still the same card */
    test_env_free(env);
}

static void test_a_held_row_reorders_when_home_is_shown_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_RIGHT);
    fake_movie more[] = {abc[0], abc[1], abc[2], movie(4, "D", 0)};
    fake_radarr_serve_movies(&env->http, more, 4);
    quick_check_with_news(env, false);
    /* The Menu over Home doesn't count as leaving. */
    press(core, BS_ACTION_MENU);
    press(core, BS_ACTION_BACK);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "A | B | C | D");
    press(core, BS_ACTION_SELECT); /* B's page */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    press(core, BS_ACTION_BACK);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "D | A | B | C");
    CHECK_STR(focused_line(core), "B");
    test_env_free(env);
}

/* The card labelled `label` in a row, or NULL. */
static const bs_model_item *row_card(const bs_model_section *row, const char *label)
{
    for (size_t i = 0; row && i < row->item_count; i++)
        if (row->items[i].lines[0] && strcmp(row->items[i].lines[0], label) == 0)
            return &row->items[i];
    return NULL;
}

/* Ticket 29: the held row keeps its order, never its old cards: a poster
 * replaced in the same sync shows its new handle at once, and the
 * Artwork port is asked for it and forgets the old one. */
static void test_a_held_row_shows_new_art_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_RIGHT);
    const bs_model_item *b = row_card(home_row(core, MOVIES_ROW), "B");
    CHECK(b && b->images[BS_IMAGE_POSTER] && strcmp(b->images[BS_IMAGE_POSTER], "radarr:2:poster:1") == 0);
    fake_artwork_reset(&env->artwork);
    fake_movie more[] = {abc[0], abc[1], abc[2], movie(4, "D", 0)};
    more[1].poster = "2"; /* Radarr's nightly refresh rewrote B's poster */
    fake_radarr_serve_movies(&env->http, more, 4);
    quick_check_with_news(env, false);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "A | B | C | D"); /* held */
    CHECK_STR(focused_line(core), "B");
    b = row_card(home_row(core, MOVIES_ROW), "B");
    CHECK(b != NULL);
    if (b)
        CHECK_STR(b->images[BS_IMAGE_POSTER], "radarr:2:poster:2");
    CHECK(fake_artwork_has(&env->artwork, "forget radarr:2:poster:1"));
    CHECK_INT(fake_artwork_count(&env->artwork, "request poster radarr:2:poster:2 "), 1);
    test_env_free(env);
}

static void test_rows_focus_is_not_in_take_their_new_order_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    CHECK(focus_in(core, EPISODES_ROW));
    fake_movie more[] = {abc[0], abc[1], abc[2], movie(4, "D", 0)};
    fake_radarr_serve_movies(&env->http, more, 4);
    quick_check_with_news(env, false);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "D | A | B | C");
    CHECK(focus_in(core, EPISODES_ROW));
    test_env_free(env);
}

static void test_a_removed_home_card_moves_focus_to_its_nearest_neighbour(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "B");
    fake_movie fewer[] = {abc[0], abc[2]};
    fake_radarr_serve_movies(&env->http, fewer, 2);
    quick_check_with_news(env, false);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "A | C");
    CHECK_STR(focused_line(core), "C");
    /* The last one goes too: the nearest is now on its left. */
    fake_movie only_a[] = {abc[0]};
    fake_radarr_serve_movies(&env->http, only_a, 1);
    quick_check_with_news(env, false);
    CHECK_STR(focused_line(core), "A");
    test_env_free(env);
}

static void test_the_movies_grid_keeps_focus_on_the_same_movie(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    test_open_section(core, BS_RAIL_MOVIES);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core), "B");
    fake_movie more[] = {movie(5, "AA", 1), abc[0], abc[1], abc[2]};
    fake_radarr_serve_movies(&env->http, more, 4);
    quick_check_with_news(env, false);
    CHECK_LABELS(grid(core), "A | AA | B | C");
    CHECK_STR(focused_line(core), "B");
    fake_movie without_b[] = {more[0], abc[0], abc[2]};
    fake_radarr_serve_movies(&env->http, without_b, 3);
    quick_check_with_news(env, false);
    CHECK_STR(focused_line(core), "C"); /* the nearest: B's place */
    test_env_free(env);
}

static void test_the_series_page_keeps_focus_on_the_same_episode_row(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    CHECK(open_series(core, "tvdb:81"));
    CHECK(focus_row(core, "Season 1", "S1·E2"));
    /* A new Episode file before it (S1·E1 had none... here: one more after). */
    fake_series grown = series(1, 81, "Show", 3, 1);
    grown.stats = "grown";
    fake_sonarr_serve(&env->http, &grown, 1);
    history(env, "[]", IMPORTED);
    advance(env, QUICK);
    CHECK(row(core, "S1·E3") != NULL);
    CHECK_STR(focused_line(core), "S1·E2");
    test_env_free(env);
}

/* ---- An empty reply (CD-11) -------------------------------------------------------- */

#define EMPTY_MOVIES                                                                                               \
    "Radarr says it has no Movies. Showing your library as of 15 minutes ago. If it says the same at the next "  \
    "check, bigscreen will show none."

/* The Movies grid's labels, after opening it (then Home again). */
static void check_movies(bs_core *core, const char *expected)
{
    test_open_section(core, BS_RAIL_MOVIES);
    const bs_model_section *g = grid(core);
    if (*expected)
        CHECK_LABELS(g, expected);
    else
        CHECK(!g || g->item_count == 0);
    test_open_section(core, BS_RAIL_HOME);
}

static void test_an_empty_reply_from_a_source_that_had_movies_is_not_believed_at_once(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    fake_artwork_reset(&env->artwork);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    check_movies(core, "A | B | C");
    CHECK_STR(notice(core, "source:radarr"), EMPTY_MOVIES);
    CHECK_INT(fake_artwork_count(&env->artwork, "forget"), 0);
    test_env_free(env);
}

static void test_the_second_empty_reply_is_believed(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    quick_check_with_news(env, false);
    size_t asked = calls(env, RADARR_HISTORY);
    /* The next check is the retry light sync (no history asked). */
    advance(env, QUICK);
    CHECK_INT(calls(env, RADARR_HISTORY), asked);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    check_movies(core, "");
    CHECK(notice(core, "source:radarr") == NULL);
    CHECK(fake_artwork_has(&env->artwork, "forget radarr:1:poster:1"));
    test_env_free(env);
}

static void test_a_good_reply_in_between_starts_the_count_again(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    quick_check_with_news(env, false);
    fake_radarr_serve_movies(&env->http, abc, 3); /* the same reply as at start-up */
    advance(env, QUICK);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    CHECK(notice(core, "source:radarr") == NULL);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 4);
    check_movies(core, "A | B | C");
    CHECK(notice(core, "source:radarr") != NULL);
    test_env_free(env);
}

static void test_the_count_survives_a_restart(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    quick_check_with_news(env, false);
    check_movies(core, "A | B | C");
    test_env_stop(env);
    core = test_env_start(env);
    bs_core_tick(core); /* the start-up light sync, on the same empty reply */
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    check_movies(core, "");
    CHECK(notice(core, "source:radarr") == NULL);
    test_env_free(env);
}

static void test_a_reply_with_no_usable_records_counts_as_empty(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    fake_http_respond(&env->http, FAKE_RADARR_MOVIES_URL, 200, "[{}]");
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    check_movies(core, "A | B | C");
    CHECK_STR(notice(core, "source:radarr"), EMPTY_MOVIES);
    test_env_free(env);
}

static void test_an_empty_series_list_is_believed_the_second_time(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    CHECK(home_row(core, EPISODES_ROW) != NULL);
    fake_sonarr_serve(&env->http, NULL, 0);
    history(env, "[]", IMPORTED);
    advance(env, QUICK);
    history(env, "[]", "[]");
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    CHECK(home_row(core, EPISODES_ROW) != NULL);
    CHECK_STR(notice(core, "source:sonarr"),
              "Sonarr says it has no Series. Showing your library as of 15 minutes ago. If it says the same at the "
              "next check, bigscreen will show none.");
    size_t asked = calls(env, SONARR_HISTORY);
    advance(env, QUICK);
    CHECK_INT(calls(env, SONARR_HISTORY), asked);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 3);
    CHECK(home_row(core, EPISODES_ROW) == NULL);
    CHECK(notice(core, "source:sonarr") == NULL);
    test_env_free(env);
}

/* ---- Removal and re-adding -------------------------------------------------------- */

static void test_an_open_movie_page_stays_with_no_longer_in_the_library(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    test_open_section(core, BS_RAIL_MOVIES);
    press(core, BS_ACTION_RIGHT);
    press(core, BS_ACTION_SELECT); /* B's page */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    fake_movie without_b[] = {abc[0], abc[2]};
    fake_radarr_serve_movies(&env->http, without_b, 2);
    quick_check_with_news(env, false);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(model(core)->info.title, "B");
    const bs_model_section *buttons = page_buttons(core);
    CHECK(buttons && buttons->item_count == 1);
    CHECK_STR(buttons->items[0].lines[0], "No longer in the Library");
    CHECK(buttons->items[0].disabled);
    CHECK(bs_model_focused(model(core)) == NULL);
    press(core, BS_ACTION_SELECT); /* nothing to press */
    CHECK_INT(env->player.commands.count, 0);
    CHECK(fake_artwork_has(&env->artwork, "forget radarr:2:poster:1"));
    /* Back: the grid without it, focus on its neighbour. */
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    CHECK(grid_item(core, "tmdb:602") == NULL);
    CHECK_STR(focused_line(core), "C");
    /* And it left Home too. */
    test_open_section(core, BS_RAIL_HOME);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "A | C");
    test_env_free(env);
}

static void test_a_movie_whose_file_goes_leaves_the_library_with_its_page_open(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT); /* A's page, from Home */
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    fake_movie no_file[] = {abc[0], abc[1], abc[2]};
    no_file[0].file = NULL;
    fake_radarr_serve_movies(&env->http, no_file, 3);
    history(env, DELETED, "[]");
    advance(env, QUICK);
    CHECK_STR(page_buttons(core)->items[0].lines[0], "No longer in the Library");
    press(core, BS_ACTION_BACK);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "B | C");
    test_env_free(env);
}

/* As start_home, with a second Series beside tvdb:81, so a reply that drops
 * tvdb:81 isn't empty (an empty one is believed only the second time, CD-11). */
static fake_series two_series[2];
static bs_core *start_home_with_two_series(test_env *env)
{
    abc[0] = movie(1, "A", 2);
    abc[1] = movie(2, "B", 3);
    abc[2] = movie(3, "C", 4);
    two_series[0] = series(1, 81, "Show", 2, 1);
    two_series[1] = series(2, 82, "Other", 1, 1);
    fake_radarr_serve_movies(&env->http, abc, 3);
    fake_sonarr_serve(&env->http, two_series, 2);
    history(env, "[]", "[]");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static void test_an_open_series_page_stays_with_no_longer_in_the_library(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home_with_two_series(env);
    CHECK(open_series(core, "tvdb:81"));
    fake_sonarr_serve(&env->http, &two_series[1], 1);
    history(env, "[]", IMPORTED);
    advance(env, QUICK);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(main_label(core), "No longer in the Library");
    const bs_model_item *button = main_button(core);
    CHECK(button && button->disabled);
    press(core, BS_ACTION_BACK);
    CHECK(grid_item(core, "tvdb:81") == NULL);
    test_env_free(env);
}

/* CS-12. The focused Episode row goes in a sync: focus stays at its place
 * (the neighbour that took it), not the Season's first row. */
static void test_a_removed_focused_episode_row_moves_focus_to_its_neighbour(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    fake_series four = series(1, 81, "Show", 4, 1);
    four.stats = "four";
    fake_sonarr_serve(&env->http, &four, 1);
    history(env, "[]", imported_before_next_check(env));
    advance(env, QUICK);
    CHECK(open_series(core, "tvdb:81"));
    CHECK(focus_row(core, "Season 1", "S1·E3"));
    fake_episode kept[] = {four.episodes[0], four.episodes[1], four.episodes[3]};
    fake_series without_e3 = four;
    without_e3.episodes = kept;
    without_e3.episode_count = 3;
    without_e3.stats = "three";
    fake_sonarr_serve(&env->http, &without_e3, 1);
    history(env, "[]", imported_before_next_check(env));
    advance(env, QUICK);
    CHECK(row(core, "S1·E3") == NULL);
    CHECK_STR(focused_line(core), "S1·E4");
    test_env_free(env);
}

/* CS-12. A Series that left the Library with its page open: its rows are
 * dimmed and OK on one plays nothing. */
static void test_the_rows_of_a_series_that_left_the_library_play_nothing(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home_with_two_series(env);
    CHECK(open_series(core, "tvdb:81"));
    CHECK(focus_row(core, "Season 1", "S1·E1"));
    fake_sonarr_serve(&env->http, &two_series[1], 1);
    history(env, "[]", IMPORTED);
    advance(env, QUICK);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(main_label(core), "No longer in the Library");
    const bs_model_item *first = row(core, "S1·E1");
    CHECK(first && first->disabled);
    size_t shots = env->player.commands.count;
    press(core, BS_ACTION_DOWN); /* to the rows, wherever focus rested */
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_INT(env->player.commands.count, shots);
    test_env_free(env);
}

static void test_a_removed_title_re_added_comes_back_with_its_watch_state(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home(env);
    test_open_section(core, BS_RAIL_MOVIES);
    CHECK(menu_choose(core, "Mark watched")); /* A */
    fake_movie without_a[] = {abc[1], abc[2]};
    fake_radarr_serve_movies(&env->http, without_a, 2);
    quick_check_with_news(env, false);
    CHECK(grid_item(core, "tmdb:601") == NULL);
    /* Re-added in Radarr: a new Radarr id, the same TMDB id. */
    fake_movie back[] = {abc[0], abc[1], abc[2]};
    back[0].id = 9;
    fake_radarr_serve_movies(&env->http, back, 3);
    quick_check_with_news(env, false);
    CHECK(grid_item(core, "tmdb:601") && grid_item(core, "tmdb:601")->watched);
    test_env_free(env);
}

/* ---- During playback ----------------------------------------------------------------- */

/* start_home with `intervals` (config lines, "" for the defaults) and a
 * path map to the share, so Movie A can play. */
static bs_core *start_home_with_film(test_env *env, const char *intervals)
{
    char *toml = bs_xasprintf("%s%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", intervals, test_minimal_config,
                              env->share_dir);
    CHECK(test_env_load_config(env, toml)->config != NULL);
    free(toml);
    test_env_write(env, "share/x.mkv", "not really a video", 0644);
    return start_home(env);
}

/* From Home as start_home left it: Play A; the film is playing. */
static void play_a(bs_core *core)
{
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_SELECT); /* Play A */
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = 5400});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});
}

/* start_home_with_film, then Play A. */
static bs_core *start_playing(test_env *env, const char *intervals)
{
    bs_core *core = start_home_with_film(env, intervals);
    play_a(core);
    return core;
}

/* Codex R3C-3: the want-Series mark for a rename fails during a film, so
 * the full sweep it asks for waits, and the app quits before the film
 * ends. The history cursor must not be stored past the rename: the next
 * launch's quick check asks history from before it again, and fetches the
 * Series. Sonarr's history here answers honestly by `since`. */
static void test_a_rename_whose_mark_failed_during_a_film_is_fetched_after_a_restart(void)
{
    test_env *env = test_env_new();
    start_playing(env, "");
    const char *renamed[] = {"/tv/Show/S01E01 - Pilot.mkv", "/tv/Show/S01E02 - Second.mkv"};
    char *before = file_path_of(env, 8101);
    CHECK(before && strcmp(before, renamed[0]) != 0);
    one_series[0].file_paths = renamed;
    fake_sonarr_serve(&env->http, one_series, 1);
    sqlite3 *db = bs_core_library_db(env->core);
    CHECK(sqlite3_exec(db,
                       "CREATE TEMP TRIGGER refuse_want BEFORE UPDATE ON main.series WHEN NEW.stats IS NULL"
                       " BEGIN SELECT RAISE(FAIL, 'refused by the test'); END",
                       NULL, NULL, NULL) == SQLITE_OK);
    /* Asked from before 00:05: the rename and a later import. From after
     * it (the cursor a stored 00:10 record gives): the import only. */
    fake_http_respond(&env->http, RADARR_HISTORY "*", 200, "[]");
    fake_http_respond(&env->http, SONARR_HISTORY "*", 200,
                      "[{\"eventType\":\"downloadFolderImported\",\"date\":\"2026-11-09T00:10:00Z\"}]");
    fake_http_respond(&env->http, SONARR_HISTORY "?date=2026-11-08*", 200,
                      "[{\"eventType\":\"episodeFileRenamed\",\"seriesId\":1,\"date\":\"2026-11-09T00:05:00Z\"},"
                      "{\"eventType\":\"downloadFolderImported\",\"date\":\"2026-11-09T00:10:00Z\"}]");
    size_t episodes = calls(env, FAKE_SONARR_EPISODES_URL);
    advance(env, QUICK);
    CHECK_INT(top_kind(env->core), BS_SCREEN_playback);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), episodes); /* the sweep waits for the film */
    CHECK(sqlite3_exec(db, "DROP TRIGGER temp.refuse_want", NULL, NULL, NULL) == SQLITE_OK);
    /* Quit during the film, and launch again: the sweep was recent, so a
     * light sync, which fetches no Series' Episodes (no statistics moved). */
    restart(env);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), episodes);
    advance(env, QUICK);
    char *after = file_path_of(env, 8101);
    CHECK_STR(after, renamed[0]);
    free(before);
    free(after);
    test_env_free(env);
}

/* A number from catalog.db (`sql` with ?1 = key), or NO_ROW. */
static int64_t catalog_int(test_env *env, const char *sql, const char *key)
{
    sqlite3 *db = open_db(bs_dirs_catalog_db(&env->dirs), SQLITE_OPEN_READONLY);
    int64_t out = NO_ROW;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

/* When `source`'s last sync was stored ("Showing your library as of"). */
static int64_t last_sync_of(test_env *env, const char *source)
{
    char key[32];
    snprintf(key, sizeof key, "last_sync_%s", source);
    return catalog_int(env, "SELECT CAST(value AS INTEGER) FROM store_info WHERE key = ?1", key);
}

/* The light syncs of both sources start before Play (in a pause, say):
 * their answers come in once the film is on. Radarr gains Movie D, Sonarr
 * a third Episode of the Show. */
static void syncs_answered_during_the_film(test_env *env, bs_core *core)
{
    static fake_movie more[4];
    static fake_series grown[1];
    more[0] = abc[0];
    more[1] = abc[1];
    more[2] = abc[2];
    more[3] = movie(4, "D", 0);
    grown[0] = series(1, 81, "Show", 3, 1); /* its statistics move */
    fake_radarr_serve_movies(&env->http, more, 4);
    fake_sonarr_serve(&env->http, grown, 1);
    env->http.hold = true;
    quick_check_with_news(env, true);
    CHECK(fake_http_release_one(&env->http, RADARR_HISTORY));
    CHECK(fake_http_release_one(&env->http, SONARR_HISTORY));
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    play_a(core);
    env->http.hold = false;
    fake_http_release(&env->http); /* /movie and /series; the Episodes answer inside start */
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), 2);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
}

static void test_a_sync_due_during_playback_waits_for_pause_or_stop(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playing(env, "");
    fake_artwork_reset(&env->artwork);
    fake_movie more[] = {abc[0], abc[1], abc[2], movie(4, "D", 0)};
    fake_radarr_serve_movies(&env->http, more, 4);
    size_t asked = calls(env, RADARR_HISTORY);
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, RADARR_HISTORY), asked + 1);
    /* The light sync it asks for waits for the film. */
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK(fake_artwork_count(&env->artwork, "request poster radarr:4:") == 0);
    press(core, BS_ACTION_BACK); /* "Stop watching?" */
    ANSWER_STOP(core);           /* stop */
    bs_core_tick(core);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK(fake_artwork_count(&env->artwork, "request poster radarr:4:") == 1);
    CHECK(fake_artwork_has(&env->artwork, "paused no"));
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_LABELS(home_row(core, MOVIES_ROW), "D | A | B | C");
    test_env_free(env);
}

static void test_pausing_lets_the_waiting_sync_start(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playing(env, "");
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1);
    press(core, BS_ACTION_PLAY_PAUSE);
    bs_core_tick(core);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    test_env_free(env);
}

static void test_a_quick_check_still_runs_during_playback(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playing(env, "");
    size_t asked = calls(env, RADARR_HISTORY);
    advance(env, QUICK);
    CHECK_INT(calls(env, RADARR_HISTORY), asked + 1);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    test_env_free(env);
}

/* The spin the shared due check prevents: a held sync must not make the
 * deadline "now", or the loop would tick without end through the film. */
static void test_a_waiting_sync_does_not_keep_the_core_ticking(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playing(env, "");
    quick_check_with_news(env, false);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1); /* a light sync waits */
    CHECK(bs_core_next_deadline_ms(core) > env->clock.monotonic_ms);
    test_env_free(env);
}

static void test_no_more_quick_checks_while_a_light_sync_waits(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playing(env, "");
    quick_check_with_news(env, false);
    size_t asked = calls(env, RADARR_HISTORY), sonarr_asked = calls(env, SONARR_HISTORY);
    for (int i = 0; i < 3; i++)
        advance(env, QUICK);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(calls(env, RADARR_HISTORY), asked);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 1);
    CHECK_INT(calls(env, SONARR_HISTORY), sonarr_asked + 3); /* the other source carries on */
    test_env_free(env);
}

static void test_a_sweep_due_during_playback_runs_after_it(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_playing(env, "quick_check_interval = \"1m\"\nfull_sweep_interval = \"1h\"\n");
    size_t episodes = calls(env, FAKE_SONARR_EPISODES_URL), movies = calls(env, FAKE_RADARR_MOVIES_URL);
    for (int i = 0; i < 60; i++)
        advance(env, MIN_MS);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), episodes);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), movies);
    press(core, BS_ACTION_BACK); /* "Stop watching?" */
    ANSWER_STOP(core);           /* stop */
    bs_core_tick(core);
    CHECK_INT(calls(env, FAKE_SONARR_EPISODES_URL), episodes + 1); /* every Series: the one there is */
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), movies + 1);
    test_env_free(env);
}

static void test_a_sync_in_flight_when_a_film_starts_commits_at_the_next_pause(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home_with_film(env, "");
    int64_t radarr_synced = last_sync_of(env, "radarr"), sonarr_synced = last_sync_of(env, "sonarr");
    CHECK(radarr_synced > 0 && sonarr_synced > 0);
    fake_artwork_reset(&env->artwork);
    syncs_answered_during_the_film(env, core);
    /* Nothing is committed during the film, and the wait doesn't spin. */
    CHECK(fake_artwork_count(&env->artwork, "request poster radarr:4:") == 0);
    CHECK_INT(last_sync_of(env, "radarr"), radarr_synced);
    CHECK_INT(last_sync_of(env, "sonarr"), sonarr_synced);
    CHECK(bs_core_next_deadline_ms(core) > env->clock.monotonic_ms);
    /* Paused: both commit at the next tick, without asking again. */
    press(core, BS_ACTION_PLAY_PAUSE);
    CHECK(bs_core_next_deadline_ms(core) <= env->clock.monotonic_ms);
    bs_core_tick(core);
    CHECK(fake_artwork_count(&env->artwork, "request poster radarr:4:") == 1);
    CHECK_INT(last_sync_of(env, "radarr"), env->clock.wall_ms);
    CHECK_INT(last_sync_of(env, "sonarr"), env->clock.wall_ms);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 2);
    CHECK_INT(calls(env, FAKE_SONARR_SERIES_URL), 2);
    test_env_free(env);
}

/* bigscreen is closed while the commits wait for the film: what they kept
 * is freed (the sanitizer gate sees any leak), and the next start syncs. */
static void test_a_waiting_commit_survives_closing_the_core(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_home_with_film(env, "");
    syncs_answered_during_the_film(env, core);
    const char *movie_d = "SELECT COUNT(*) FROM movie WHERE key = ?1";
    const char *episode = "SELECT COUNT(*) FROM episode WHERE key = ?1";
    CHECK_INT(catalog_int(env, movie_d, "tmdb:604"), 0);
    CHECK_INT(catalog_int(env, episode, "tvdb:81:ep:8103"), 0);
    test_env_stop(env);
    test_env_start(env);
    bs_core_tick(env->core);
    CHECK_INT(calls(env, FAKE_RADARR_MOVIES_URL), 3);
    CHECK_INT(catalog_int(env, movie_d, "tmdb:604"), 1);
    CHECK_INT(catalog_int(env, episode, "tvdb:81:ep:8103"), 1);
    test_env_free(env);
}

/* ---- A Sonarr sync with failed Episode fetches (code review KD-05) ---------------- */

#define EPISODES_TIMED_OUT                                                                                         \
    "Sonarr at http://sonarr.test:8989 didn't answer within 120 seconds. Check sonarr.url and that Sonarr is "    \
    "running."

static void test_a_first_launch_whose_episode_fetches_all_fail_raises_the_notice(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    char *u1 = fake_sonarr_episodes_url(1), *u2 = fake_sonarr_episodes_url(2);
    fake_sonarr_serve(&env->http, two, 2);
    fake_http_fail(&env->http, u1, BS_HTTP_TIMEOUT);
    fake_http_fail(&env->http, u2, BS_HTTP_TIMEOUT);
    fake_radarr_serve_movies(&env->http, NULL, 0);
    history(env, "[]", "[]");
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_STR(notice(core, "source:sonarr"), "Can't get the Episodes of 2 Series from Sonarr. " EPISODES_TIMED_OUT);
    /* No whole sync is on record: the next launch is still a first one. */
    CHECK_INT(last_sync_of(env, "sonarr"), NO_ROW);
    free(u1);
    free(u2);
    test_env_free(env);
}

static void test_one_failing_series_keeps_the_last_sync_time_and_the_notice_until_a_clean_sync(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    start_with(env, two, 2);
    int64_t synced = last_sync_of(env, "sonarr");
    CHECK(synced > 0);
    CHECK(notice(env->core, "source:sonarr") == NULL);
    /* History names Series 1, and its Episode fetch times out. */
    char *u1 = fake_sonarr_episodes_url(1);
    fake_http_fail(&env->http, u1, BS_HTTP_TIMEOUT);
    sonarr_quick_check(env, NAMES_SERIES_1);
    CHECK_INT(calls(env, u1), 2);
    CHECK_INT(last_sync_of(env, "sonarr"), synced);
    CHECK_STR(notice(env->core, "source:sonarr"),
              "Can't get the Episodes of 1 Series from Sonarr. Showing your library as of 15 minutes ago. "
              EPISODES_TIMED_OUT);
    /* The retry fails too: the Notice stays as it was, and so does the time. */
    advance(env, QUICK);
    CHECK_INT(calls(env, u1), 3);
    CHECK_INT(last_sync_of(env, "sonarr"), synced);
    CHECK_STR(notice(env->core, "source:sonarr"),
              "Can't get the Episodes of 1 Series from Sonarr. Showing your library as of 15 minutes ago. "
              EPISODES_TIMED_OUT);
    /* Sonarr serves it again: the next sync is whole and clears it. */
    fake_sonarr_serve(&env->http, two, 2);
    advance(env, QUICK);
    CHECK_INT(calls(env, u1), 4);
    CHECK(last_sync_of(env, "sonarr") > synced);
    CHECK(notice(env->core, "source:sonarr") == NULL);
    free(u1);
    test_env_free(env);
}

static void test_a_partial_sync_keeps_a_can_t_reach_notice_that_is_up(void)
{
    test_env *env = test_env_new();
    fake_series two[] = {series(1, 81, "One", 1, 50), series(2, 82, "Two", 1, 50)};
    start_with(env, two, 2);
    /* A light sync can't reach Sonarr at all. */
    fake_http_fail(&env->http, FAKE_SONARR_SERIES_URL, BS_HTTP_CONNECT_FAILED);
    sonarr_quick_check(env, NAMES_SERIES_1);
    const char *sentence = notice(env->core, "source:sonarr");
    CHECK(sentence != NULL && strncmp(sentence, "Can't reach Sonarr.", 19) == 0);
    char *before = bs_xstrdup(sentence ? sentence : "");
    /* The retry reaches it, but Series 1's Episodes still fail. */
    char *u1 = fake_sonarr_episodes_url(1);
    fake_sonarr_serve(&env->http, two, 2);
    fake_http_fail(&env->http, u1, BS_HTTP_TIMEOUT);
    advance(env, QUICK);
    CHECK_INT(calls(env, u1), 2);
    CHECK_STR(notice(env->core, "source:sonarr"), before);
    free(before);
    free(u1);
    test_env_free(env);
}

int main(void)
{
    RUN(test_a_quick_check_asks_both_sources_for_history_every_15_minutes);
    RUN(test_anything_new_in_history_escalates_to_a_light_sync_of_that_source);
    RUN(test_grabs_and_failed_downloads_do_not_escalate);
    RUN(test_a_due_check_with_no_http_start_ends_as_failed_and_the_schedule_moves_on);
    RUN(test_a_check_is_also_due_when_the_wall_clock_is_an_interval_past_the_last_one);
    RUN(test_the_next_since_comes_from_the_sources_clock);
    RUN(test_a_failure_is_retried_at_the_next_scheduled_check);
    RUN(test_a_full_sweep_runs_at_first_startup_and_then_daily);
    RUN(test_startup_sweeps_only_when_the_last_sweep_is_older_than_the_interval);
    RUN(test_a_fetch_that_failed_in_a_full_sweep_is_asked_again_at_the_next_check);
    RUN(test_a_restart_after_a_partial_sweep_fetches_the_failed_series_at_start_up);
    RUN(test_an_unchanged_movie_reply_is_not_committed_again);
    RUN(test_a_renamed_episode_file_has_its_new_path_after_the_next_quick_check);
    RUN(test_a_rename_whose_series_mark_failed_is_fetched_by_a_full_sweep);
    RUN(test_a_rename_whose_mark_failed_during_a_film_is_fetched_after_a_restart);
    RUN(test_history_fetches_only_the_series_it_names);
    RUN(test_a_series_moved_to_another_folder_is_fetched_at_the_next_light_sync);
    RUN(test_a_record_without_a_series_id_escalates_and_names_nothing);
    RUN(test_a_named_series_is_still_fetched_after_a_restart);
    RUN(test_a_retry_light_sync_does_not_skip_history);
    RUN(test_history_is_asked_from_before_the_restart);
    RUN(test_the_intervals_come_from_the_config);
    RUN(test_refresh_catalog_on_home_runs_a_full_sweep_now);
    RUN(test_refresh_catalog_is_offered_on_an_empty_home_too);
    RUN(test_refresh_catalog_during_a_check_sweeps_when_it_ends);
    RUN(test_a_first_launch_shows_getting_your_library_until_movies_and_the_series_list_are_in);
    RUN(test_a_first_launch_with_only_series_waits_for_their_episodes);
    RUN(test_a_first_launch_with_one_source_down_shows_home_with_the_other_half);
    RUN(test_a_first_launch_with_neither_source_becomes_the_error_variant_and_retries_every_30_seconds);
    RUN(test_the_error_variant_has_try_again_and_quit);
    RUN(test_back_while_getting_the_library_asks_to_exit);
    RUN(test_slash_while_getting_the_library_does_not_leave_it);
    RUN(test_a_later_launch_shows_home_at_once_even_with_both_sources_down);
    RUN(test_deleting_the_cache_costs_only_a_refetch_and_keeps_state_db);
    RUN(test_a_sync_never_reorders_the_home_row_focus_is_in);
    RUN(test_a_held_row_reorders_when_home_is_shown_again);
    RUN(test_a_held_row_shows_new_art_at_once);
    RUN(test_rows_focus_is_not_in_take_their_new_order_at_once);
    RUN(test_a_removed_home_card_moves_focus_to_its_nearest_neighbour);
    RUN(test_the_movies_grid_keeps_focus_on_the_same_movie);
    RUN(test_the_series_page_keeps_focus_on_the_same_episode_row);
    RUN(test_an_empty_reply_from_a_source_that_had_movies_is_not_believed_at_once);
    RUN(test_the_second_empty_reply_is_believed);
    RUN(test_a_good_reply_in_between_starts_the_count_again);
    RUN(test_the_count_survives_a_restart);
    RUN(test_a_reply_with_no_usable_records_counts_as_empty);
    RUN(test_an_empty_series_list_is_believed_the_second_time);
    RUN(test_an_open_movie_page_stays_with_no_longer_in_the_library);
    RUN(test_a_movie_whose_file_goes_leaves_the_library_with_its_page_open);
    RUN(test_an_open_series_page_stays_with_no_longer_in_the_library);
    RUN(test_a_removed_focused_episode_row_moves_focus_to_its_neighbour);
    RUN(test_the_rows_of_a_series_that_left_the_library_play_nothing);
    RUN(test_a_removed_title_re_added_comes_back_with_its_watch_state);
    RUN(test_a_sync_due_during_playback_waits_for_pause_or_stop);
    RUN(test_pausing_lets_the_waiting_sync_start);
    RUN(test_a_quick_check_still_runs_during_playback);
    RUN(test_a_waiting_sync_does_not_keep_the_core_ticking);
    RUN(test_no_more_quick_checks_while_a_light_sync_waits);
    RUN(test_a_sweep_due_during_playback_runs_after_it);
    RUN(test_a_sync_in_flight_when_a_film_starts_commits_at_the_next_pause);
    RUN(test_a_waiting_commit_survives_closing_the_core);
    RUN(test_a_first_launch_whose_episode_fetches_all_fail_raises_the_notice);
    RUN(test_one_failing_series_keeps_the_last_sync_time_and_the_notice_until_a_clean_sync);
    RUN(test_a_partial_sync_keeps_a_can_t_reach_notice_that_is_up);
    return test_report();
}
