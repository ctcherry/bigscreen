/* Home (ticket 15): the start screen, its four rows and their rules
 * (wayfinder 04), the cross-row dedup, the cap, the order, focus and the
 * information area, what Select does, and the two empty states. Fake
 * Radarr/Sonarr catalogs and the fake Clock in; the Screen Model out.
 *
 * Watch State: Movie Resume Points are made by playing where it matters
 * (the Continue Watching → resume test). Episodes can't be played until
 * ticket 14, so Episode Watch State, Follow State and times are seeded the
 * way an earlier session would have left them: the core is stopped, rows
 * are written to state.db, and it starts again. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "core/core_internal.h"
#include "core/log.h"
#include "core/tunables.h"
#include "harness.h"

#define NOW 1794182400000LL /* the fake Clock's wall time, 2026-11-09T00:00:00Z */
#define DAY (24LL * 60 * 60 * 1000)
#define OLD "2026-01-01T00:00:00Z" /* long before the 30-day window */

#define EMPTY_LIBRARY "Nothing to watch yet. Movies and Series appear here once Radarr and Sonarr have files."
#define EMPTY_ROWS "Pick something from Movies or Series to get started."

/* ---- Driving it ------------------------------------------------------------ */

static void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static void press_n(bs_core *core, bs_action action, int n)
{
    while (n-- > 0)
        press(core, action);
}
static const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

/* ISO 8601 for `ms` (wall clock), from a small pool that lives for the test. */
static const char *iso(int64_t ms)
{
    static char pool[256][32];
    static size_t next;
    char *out = pool[next++ % 256];
    struct tm tm;
    bs_gmtime(ms / 1000, &tm);
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return out;
}

static const char *days_ago(double days) { return iso(NOW - (int64_t)(days * DAY)); }

/* Keys as the stores use them. */
static const char *series_key(long long tvdb)
{
    static char pool[64][32];
    static size_t next;
    char *out = pool[next++ % 64];
    snprintf(out, 32, "tvdb:%lld", tvdb);
    return out;
}
static const char *ep_key(long long tvdb, int number)
{
    static char pool[64][48];
    static size_t next;
    char *out = pool[next++ % 64];
    snprintf(out, 48, "tvdb:%lld:ep:%lld", tvdb, tvdb * 100 + number);
    return out;
}

/* A Series with `count` Season 1 Episodes, each with its own file added at
 * `added`; Episode N has tvdbId tvdb*100+N and title "Ep N". Episodes come
 * from a pool the test can change before serving. */
static fake_episode ep_pool[1024];
static size_t ep_used;
static const char *const ep_titles[] = {"Ep 0", "Ep 1", "Ep 2", "Ep 3", "Ep 4", "Ep 5", "Ep 6", "Ep 7", "Ep 8", "Ep 9"};

static fake_series a_series(long long tvdb, const char *title, int count, const char *added)
{
    fake_episode *eps = &ep_pool[ep_used];
    ep_used += (size_t)count;
    for (int i = 0; i < count; i++)
        eps[i] = (fake_episode){1, i + 1, tvdb * 100 + i + 1, ep_titles[(i + 1) % 10], "2025-01-01T02:00:00Z",
                                tvdb * 100 + i + 1, added, 50};
    return (fake_series){.tvdb = tvdb, .title = title, .year = 2025, .poster = "p", .fanart = "f",
                         .episodes = eps, .episode_count = (size_t)count};
}

/* An Episode of a_series' pool, to change before serving. */
static fake_episode *ep_of(const fake_series *s, int number) { return (fake_episode *)&s->episodes[number - 1]; }

static fake_movie a_movie(long long tmdb, const char *title, const char *added)
{
    return (fake_movie){.tmdb = tmdb, .title = title, .year = 2020, .file = "/movies/x.mkv", .date_added = added};
}

/* Serves both catalogs, starts the core and lets the startup sync run. */
static bs_core *start(test_env *env, const fake_movie *movies, size_t movie_count, const fake_series *series,
                      size_t series_count)
{
    fake_radarr_serve_movies(&env->http, movies, movie_count);
    fake_sonarr_serve(&env->http, series, series_count);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* Stops the core, runs `sql` on state.db and starts it again (its startup
 * sync runs against the same catalogs). */
static bs_core *seed(test_env *env, const char *sql)
{
    test_env_stop(env);
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL);
    free(path);
    char *error = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &error) != SQLITE_OK) {
        fprintf(stderr, "seed: %s\n%s\n", error, sql);
        sqlite3_free(error);
        CHECK(!"seed failed");
    }
    sqlite3_close(db);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* A watch_state row: Watched (at watched_at), or a Resume Point (played at
 * played_at). Times are ms before NOW. */
static char *resume_row(const char *key, int64_t resume_ms, int64_t played_ago)
{
    return bs_xasprintf("INSERT OR REPLACE INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms)"
                        " VALUES ('%s', 0, %lld, 3000000, %lld);",
                        key, (long long)resume_ms, (long long)(NOW - played_ago));
}
static char *watched_row(const char *key, int64_t watched_ago)
{
    return bs_xasprintf("INSERT OR REPLACE INTO watch_state (key, watched, last_played_ms, watched_at_ms)"
                        " VALUES ('%s', 1, %lld, %lld);",
                        key, (long long)(NOW - watched_ago), (long long)(NOW - watched_ago));
}
static char *follow_row(const char *series, const char *follow)
{
    return bs_xasprintf("INSERT OR REPLACE INTO series_state (key, follow_state) VALUES ('%s', '%s');", series, follow);
}

/* Joins rows of SQL (each malloc'd; freed here), NULL-terminated. */
static char *sql_of(char *first, ...);
#include <stdarg.h>
static char *sql_of(char *first, ...)
{
    char *out = bs_xstrdup("");
    va_list ap;
    va_start(ap, first);
    for (char *s = first; s; s = va_arg(ap, char *)) {
        char *next = bs_xasprintf("%s%s", out, s);
        free(out);
        free(s);
        out = next;
    }
    va_end(ap);
    return out;
}

static bs_core *seed_all(test_env *env, char *sql)
{
    bs_core *core = seed(env, sql);
    free(sql);
    return core;
}

/* ---- Reading Home ------------------------------------------------------------- */

static const bs_model_section *home_row(bs_core *core, const char *title)
{
    const bs_screen_model *m = model(core);
    for (size_t i = 0; i < m->section_count; i++)
        if (m->sections[i].title && strcmp(m->sections[i].title, title) == 0)
            return &m->sections[i];
    return NULL;
}

/* A row's cards as "line0 / line1" joined with " | "; "" if the row isn't there. */
static char *cards_of(bs_core *core, const char *title)
{
    const bs_model_section *s = home_row(core, title);
    char *out = bs_xstrdup("");
    for (size_t i = 0; s && i < s->item_count; i++) {
        const bs_model_item *it = &s->items[i];
        char *next = it->lines[1] && it->card != BS_CARD_POSTER
                         ? bs_xasprintf("%s%s%s / %s", out, i ? " | " : "", it->lines[0], it->lines[1])
                         : bs_xasprintf("%s%s%s", out, i ? " | " : "", it->lines[0]);
        free(out);
        out = next;
    }
    return out;
}

#define CHECK_ROW(core, title, expected)                                                   \
    do {                                                                                   \
        char *c_ = cards_of((core), (title));                                              \
        CHECK_STR(c_, (expected));                                                         \
        free(c_);                                                                          \
    } while (0)

/* The row titles on screen, in order. */
static char *row_titles(bs_core *core)
{
    const bs_screen_model *m = model(core);
    char *out = bs_xstrdup("");
    for (size_t i = 0; i < m->section_count; i++) {
        char *next = bs_xasprintf("%s%s%s", out, i ? " | " : "", m->sections[i].title ? m->sections[i].title : "-");
        free(out);
        out = next;
    }
    return out;
}

#define CHECK_ROWS(core, expected)                                                         \
    do {                                                                                   \
        char *t_ = row_titles(core);                                                       \
        CHECK_STR(t_, (expected));                                                         \
        free(t_);                                                                          \
    } while (0)

static const char *focused_row_title(bs_core *core)
{
    const bs_screen_model *m = model(core);
    return m->focus.section >= 0 ? m->sections[m->focus.section].title : NULL;
}

static const char *focused_line(bs_core *core, int line)
{
    const bs_model_item *it = bs_model_focused(model(core));
    return it ? it->lines[line] : NULL;
}

/* ---- Start screen and empty states -------------------------------------------- */

static void test_home_is_the_start_screen_with_focus_on_the_first_card(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Arrival", days_ago(2)), a_movie(2, "Brazil", days_ago(1))};
    /* The core opens on an empty catalog (Home's empty state, the rail
     * holding focus); the startup sync fills it and focus moves in. */
    bs_core *core = start(env, movies, 2, NULL, 0);
    const bs_screen_model *m = model(core);
    CHECK_INT(m->screen_count, 1);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(m->rail.current, BS_RAIL_HOME);
    CHECK(!m->rail.focused);
    CHECK_ROWS(core, "Recently Added Movies");
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    CHECK_INT(m->focus.item, 0);
    CHECK_STR(focused_line(core, 0), "Brazil"); /* newest first */
    test_env_free(env);
}

static void test_an_empty_library_says_so_with_focus_on_the_rail(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.tmdb = 1, .title = "No File Yet", .year = 2020}};
    bs_core *core = start(env, movies, 1, NULL, 0);
    const bs_screen_model *m = model(core);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_INT(m->section_count, 1);
    CHECK_INT(m->sections[0].item_count, 0);
    CHECK_STR(m->sections[0].empty_text, EMPTY_LIBRARY);
    CHECK(m->rail.focused);
    CHECK_INT(m->rail.focus_entry, BS_RAIL_HOME);
    /* Nothing to the right: the rail keeps focus. */
    press(core, BS_ACTION_RIGHT);
    CHECK(model(core)->rail.focused);
    CHECK(bs_model_focused(model(core)) == NULL);
    test_env_free(env);
}

static void test_all_rows_empty_says_pick_something_with_focus_on_the_rail(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Old Movie", OLD)};
    fake_series series[] = {a_series(10, "Old Show", 3, OLD)};
    bs_core *core = start(env, movies, 1, series, 1);
    const bs_screen_model *m = model(core);
    CHECK_INT(m->section_count, 1);
    CHECK_STR(m->sections[0].empty_text, EMPTY_ROWS);
    CHECK(m->rail.focused);
    press(core, BS_ACTION_RIGHT);
    CHECK(model(core)->rail.focused);

    /* Coming back to Home from another section keeps the rail focused too. */
    press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT); /* Movies */
    CHECK_INT(top_kind(core), BS_SCREEN_movies_grid);
    press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_SELECT); /* Home again */
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK(model(core)->rail.focused);
    test_env_free(env);
}

/* ---- Continue Watching ------------------------------------------------------------ */

static void test_continue_watching_has_partly_watched_movies_most_recent_first(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Alien", OLD), a_movie(2, "Brazil", OLD), a_movie(3, "Coco", OLD),
                           a_movie(4, "Dune", OLD)};
    start(env, movies, 4, NULL, 0);
    bs_core *core = seed_all(env, sql_of(resume_row("tmdb:1", 600000, 3 * DAY), resume_row("tmdb:2", 600000, 1 * DAY),
                                         watched_row("tmdb:3", 2 * DAY),
                                         /* Watched with a stale Resume Point: not partly watched */
                                         bs_xasprintf("INSERT INTO watch_state (key, watched, resume_ms, last_played_ms)"
                                                      " VALUES ('tmdb:4', 1, 5000, %lld);",
                                                      NOW),
                                         NULL));
    CHECK_ROW(core, "Continue Watching", "Brazil | Alien");
    const bs_model_section *s = home_row(core, "Continue Watching");
    CHECK(s && s->items[0].card == BS_CARD_LANDSCAPE);
    CHECK(s && s->items[0].progress > 0.19 && s->items[0].progress < 0.21); /* 10 of 50 min */
    test_env_free(env);
}

static void test_continue_watching_has_one_episode_per_series_its_most_recently_played(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 5, OLD), a_series(20, "Other", 3, OLD)};
    start(env, NULL, 0, series, 2);
    bs_core *core = seed_all(env, sql_of(resume_row(ep_key(10, 2), 60000, 5 * DAY),
                                         resume_row(ep_key(10, 4), 60000, 2 * DAY),
                                         resume_row(ep_key(20, 1), 60000, 3 * DAY), NULL));
    CHECK_ROW(core, "Continue Watching", "Show / S1·E4 · Ep 4 | Other / S1·E1 · Ep 1");
    test_env_free(env);
}

static void test_a_series_leaves_continue_watching_once_a_later_episode_is_watched_after(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Later Watched", 5, OLD), a_series(20, "Watched Before", 5, OLD)};
    start(env, NULL, 0, series, 2);
    bs_core *core = seed_all(env, sql_of(/* E2 paused 5 days ago, then E3 Watched 2 days ago: gone. */
                                         resume_row(ep_key(10, 2), 60000, 5 * DAY), watched_row(ep_key(10, 3), 2 * DAY),
                                         /* E3 Watched before E2's Resume Point was set: stays. */
                                         resume_row(ep_key(20, 2), 60000, 2 * DAY), watched_row(ep_key(20, 3), 5 * DAY),
                                         NULL));
    CHECK_ROW(core, "Continue Watching", "Watched Before / S1·E2 · Ep 2");
    /* The Resume Point itself is kept (state.db is untouched by the rule). */
    test_env_free(env);
}

static void test_an_ignored_series_stays_in_continue_watching(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Ignored Show", 3, days_ago(1))};
    start(env, NULL, 0, series, 1);
    bs_core *core = seed_all(env, sql_of(resume_row(ep_key(10, 1), 60000, DAY), follow_row(series_key(10), "ignored"),
                                         NULL));
    CHECK_ROWS(core, "Continue Watching");
    CHECK_ROW(core, "Continue Watching", "Ignored Show / S1·E1 · Ep 1");
    test_env_free(env);
}

static void test_a_multi_episode_file_shows_as_its_first_episode(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Double", 3, OLD)};
    ep_of(&series[0], 2)->file = ep_of(&series[0], 1)->file; /* E1 and E2 on one file */
    start(env, NULL, 0, series, 1);
    bs_core *core = seed_all(env, sql_of(resume_row(ep_key(10, 1), 60000, DAY), resume_row(ep_key(10, 2), 60000, DAY),
                                         NULL));
    CHECK_ROW(core, "Continue Watching", "Double / S1·E1–E2 · Ep 1");
    test_env_free(env);
}

/* ---- Next Up ---------------------------------------------------------------------- */

static void test_next_up_is_the_episode_after_the_furthest_watched(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 6, OLD)};
    start(env, NULL, 0, series, 1);
    /* E4 Watched, E2 rewatched later: Next Up is still E5 (never moves back,
     * never skips ahead past the gap at E3). */
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(10, 4), 10 * DAY), watched_row(ep_key(10, 2), 1 * DAY),
                                         NULL));
    CHECK_ROW(core, "Next Up", "Show / S1·E5 · Ep 5");
    CHECK(home_row(core, "Next Up")->items[0].card == BS_CARD_LANDSCAPE);
    test_env_free(env);
}

static void test_next_up_qualifies_within_6_months_of_the_last_activity(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Just In", 3, OLD), a_series(20, "Just Out", 3, OLD)};
    start(env, NULL, 0, series, 2);
    int64_t window = BS_NEXT_UP_WINDOW_DAYS * DAY;
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(10, 1), window), watched_row(ep_key(20, 1), window + 1),
                                         NULL));
    CHECK_ROW(core, "Next Up", "Just In / S1·E2 · Ep 2");
    /* A day later the first has aged out too. */
    fake_clock_advance(&env->clock, DAY);
    test_env_stop(env);
    core = test_env_start(env);
    bs_core_tick(core);
    CHECK(home_row(core, "Next Up") == NULL);
    test_env_free(env);
}

static void test_next_up_follow_state_and_new_episodes_after_being_caught_up(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {
        a_series(10, "Following Unstarted", 3, OLD),
        a_series(20, "Automatic Unstarted", 3, OLD),
        a_series(30, "Caught Up Got More", 3, OLD),
        a_series(40, "Stale", 3, OLD),
        a_series(50, "Ignored Recent", 3, OLD),
        a_series(60, "Following Stale", 3, OLD),
    };
    /* 30: E1, E2 Watched 300 days ago; E3 arrived 200 days ago, after that. */
    ep_of(&series[2], 3)->date_added = days_ago(200);
    /* 40: E1 Watched 300 days ago; E2 arrived before that. */
    ep_of(&series[3], 2)->date_added = days_ago(310);
    /* 60: E1 Watched 400 days ago; E2 arrived before that. */
    ep_of(&series[5], 2)->date_added = days_ago(500);
    start(env, NULL, 0, series, 6);
    bs_core *core = seed_all(env, sql_of(follow_row(series_key(10), "following"),
                                         watched_row(ep_key(30, 1), 300 * DAY), watched_row(ep_key(30, 2), 300 * DAY),
                                         watched_row(ep_key(40, 1), 300 * DAY),
                                         watched_row(ep_key(50, 1), 1 * DAY), follow_row(series_key(50), "ignored"),
                                         watched_row(ep_key(60, 1), 400 * DAY), follow_row(series_key(60), "following"),
                                         NULL));
    /* Ordered by the later of the last activity and the Episode's Arrival:
     * 30 (arrived 200 days ago), 10 (no activity; S1·E1 arrived on 1
     * January, about 312 days ago), then 60 (activity 400 days ago). */
    CHECK_ROW(core, "Next Up",
              "Caught Up Got More / S1·E3 · Ep 3 | Following Unstarted / S1·E1 · Ep 1 | Following Stale / S1·E2 · Ep 2");
    test_env_free(env);
}

static void test_a_next_up_episode_without_a_file_never_skips_ahead_to_the_next(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Gap", 3, OLD)};
    ep_of(&series[0], 2)->file = 0; /* aired, no file */
    start(env, NULL, 0, series, 1);
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(10, 1), DAY), NULL));
    /* It aired long ago, so E2 is a Missing card (ticket 16); E3 is not offered. */
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    test_env_free(env);
}

static void test_next_up_orders_by_the_latest_activity_or_arrival(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "A", 3, OLD), a_series(20, "B", 3, OLD), a_series(30, "C", 3, OLD)};
    start(env, NULL, 0, series, 3);
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(10, 1), 5 * DAY), watched_row(ep_key(20, 1), 1 * DAY),
                                         watched_row(ep_key(30, 1), 3 * DAY), NULL));
    CHECK_ROW(core, "Next Up", "B / S1·E2 · Ep 2 | C / S1·E2 · Ep 2 | A / S1·E2 · Ep 2");
    test_env_free(env);
}

/* ---- Recently Added --------------------------------------------------------------- */

static void test_recently_added_movies_cover_30_days_unwatched_newest_first(void)
{
    test_env *env = test_env_new();
    int64_t window = BS_RECENTLY_ADDED_WINDOW_DAYS * DAY;
    fake_movie movies[] = {
        a_movie(1, "Edge In", iso(NOW - window)),
        a_movie(2, "Edge Out", iso(NOW - window - 1000)),
        a_movie(3, "Newest", days_ago(0.5)),
        a_movie(4, "Watched New", days_ago(1)),
        a_movie(5, "Middle", days_ago(10)),
    };
    start(env, movies, 5, NULL, 0);
    bs_core *core = seed_all(env, sql_of(watched_row("tmdb:4", 0), NULL));
    CHECK_ROW(core, "Recently Added Movies", "Newest | Middle | Edge In");
    const bs_model_section *s = home_row(core, "Recently Added Movies");
    CHECK(s && s->items[0].card == BS_CARD_POSTER);
    CHECK_STR(s->items[0].lines[1], "2020");
    test_env_free(env);
}

static void test_recently_added_episodes_one_card_per_series_with_more_badge(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Binge", 6, OLD), a_series(20, "Single", 2, OLD),
                            a_series(30, "Ignored", 2, days_ago(1)), a_series(40, "Edge", 2, OLD),
                            a_series(50, "Finale", 3, days_ago(4))};
    /* Binge: E3..E6 arrived recently (E6 newest); nothing watched. */
    ep_of(&series[0], 3)->date_added = days_ago(3);
    ep_of(&series[0], 4)->date_added = days_ago(3);
    ep_of(&series[0], 5)->date_added = days_ago(2);
    ep_of(&series[0], 6)->date_added = days_ago(1);
    /* Single: E2 arrived 5 days ago. */
    ep_of(&series[1], 2)->date_added = days_ago(5);
    /* Edge: E2 just outside the window. */
    ep_of(&series[3], 2)->date_added = iso(NOW - BS_RECENTLY_ADDED_WINDOW_DAYS * DAY - 1000);
    start(env, NULL, 0, series, 5);
    /* Finale's last Episode is Watched (nothing comes after it, so no Next
     * Up): it is left out, and its card is E1 "+1 more". */
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(50, 3), 300 * DAY), follow_row(series_key(30), "ignored"),
                                         NULL));
    /* Binge: its earliest new Episode, E3, "+3 more", ordered by its newest
     * Arrival (1 day ago). */
    CHECK_ROW(core, "Recently Added Episodes", "Binge / S1·E3 · Ep 3 | Finale / S1·E1 · Ep 1 | Single / S1·E2 · Ep 2");
    const bs_model_section *s = home_row(core, "Recently Added Episodes");
    CHECK(s && s->item_count == 3);
    if (s && s->item_count == 3) {
        CHECK_STR(s->items[0].badge, "+3 more");
        CHECK_STR(s->items[1].badge, "+1 more");
        CHECK(s->items[2].badge == NULL);
        CHECK(s->items[0].card == BS_CARD_LANDSCAPE);
    }
    test_env_free(env);
}

/* ---- Dedup, cap, order -------------------------------------------------------------- */

static void test_rows_never_repeat_a_series_or_movie(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Paused New", days_ago(1)), a_movie(2, "Fresh", days_ago(2))};
    fake_series series[] = {a_series(10, "Paused Show", 3, days_ago(1)), a_series(20, "Next Show", 3, days_ago(1))};
    start(env, movies, 2, series, 2);
    bs_core *core = seed_all(env, sql_of(resume_row("tmdb:1", 600000, DAY), resume_row(ep_key(10, 2), 60000, DAY),
                                         watched_row(ep_key(10, 1), 2 * DAY), watched_row(ep_key(20, 1), 2 * DAY),
                                         NULL));
    /* Paused Show: Continue Watching only (not Next Up, not Recently
     * Added). Next Show: Next Up only (not Recently Added). */
    CHECK_ROW(core, "Continue Watching", "Paused New | Paused Show / S1·E2 · Ep 2");
    CHECK_ROW(core, "Next Up", "Next Show / S1·E2 · Ep 2");
    CHECK(home_row(core, "Recently Added Episodes") == NULL);
    CHECK_ROW(core, "Recently Added Movies", "Fresh");
    CHECK_ROWS(core, "Continue Watching | Next Up | Recently Added Movies");
    test_env_free(env);
}

static void test_each_row_is_capped_at_20(void)
{
    test_env *env = test_env_new();
    enum { N = 25 };
    fake_movie movies[N];
    char titles[N][16];
    for (int i = 0; i < N; i++) {
        snprintf(titles[i], sizeof titles[i], "M%02d", i + 1);
        movies[i] = a_movie(i + 1, titles[i], days_ago(i + 1)); /* M01 newest */
    }
    bs_core *core = start(env, movies, N, NULL, 0);
    const bs_model_section *s = home_row(core, "Recently Added Movies");
    CHECK(s != NULL);
    if (s) {
        CHECK_INT(s->item_count, BS_HOME_ROW_CAP);
        CHECK_STR(s->items[0].lines[0], "M01");
        CHECK_STR(s->items[19].lines[0], "M20");
    }
    test_env_free(env);
}

/* US-13: a row says which it is by row_id, whichever other rows show. */
static void test_home_rows_carry_a_stable_row_id(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 6, OLD)};
    start(env, NULL, 0, series, 1);
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(10, 1), DAY), NULL));
    CHECK_ROWS(core, "Next Up"); /* Continue Watching is empty */
    CHECK_INT(home_row(core, "Next Up")->row_id, 1);
    test_env_free(env);

    env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Paused", OLD), a_movie(2, "New A", days_ago(1))};
    fake_series both[] = {a_series(10, "Next", 3, OLD), a_series(20, "Fresh", 2, days_ago(1))};
    start(env, movies, 2, both, 2);
    core = seed_all(env, sql_of(resume_row("tmdb:1", 600000, DAY), watched_row(ep_key(10, 1), DAY), NULL));
    CHECK_ROWS(core, "Continue Watching | Next Up | Recently Added Episodes | Recently Added Movies");
    for (int i = 0; i < BS_MODEL_HOME_ROW_IDS; i++)
        CHECK_INT(model(core)->sections[i].row_id, i);
    test_env_free(env);
}

static void test_the_rows_come_in_order_and_up_down_move_between_them(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Paused", OLD), a_movie(2, "New A", days_ago(1)), a_movie(3, "New B", days_ago(2))};
    fake_series series[] = {a_series(10, "Next", 3, OLD), a_series(20, "Fresh", 2, days_ago(1))};
    start(env, movies, 3, series, 2);
    bs_core *core = seed_all(env, sql_of(resume_row("tmdb:1", 600000, DAY), watched_row(ep_key(10, 1), DAY), NULL));
    CHECK_ROWS(core, "Continue Watching | Next Up | Recently Added Episodes | Recently Added Movies");
    CHECK_STR(focused_row_title(core), "Continue Watching");
    press(core, BS_ACTION_UP); /* top row: stays */
    CHECK_STR(focused_row_title(core), "Continue Watching");
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_row_title(core), "Next Up");
    press_n(core, BS_ACTION_DOWN, 2);
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core, 0), "New B");
    press(core, BS_ACTION_RIGHT); /* end of the row: stays, never wraps */
    CHECK_STR(focused_line(core, 0), "New B");
    press(core, BS_ACTION_DOWN); /* bottom row: stays */
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    press(core, BS_ACTION_UP);
    press(core, BS_ACTION_DOWN); /* the row kept its position */
    CHECK_STR(focused_line(core, 0), "New B");
    press(core, BS_ACTION_LEFT);
    CHECK(!model(core)->rail.focused);
    press(core, BS_ACTION_LEFT); /* the first card: to the rail */
    CHECK(model(core)->rail.focused);
    CHECK_INT(model(core)->rail.focus_entry, BS_RAIL_HOME);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core, 0), "New A");
    test_env_free(env);
}

/* first / last (Home and End on a keyboard): the ends of the focused row,
 * which keep their positions when focus moves to another row (CS-4). */
static void test_first_and_last_go_to_the_ends_of_the_focused_row(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Paused", OLD), a_movie(2, "New A", days_ago(1)), a_movie(3, "New B", days_ago(2)),
                           a_movie(4, "New C", days_ago(3))};
    start(env, movies, 4, NULL, 0);
    bs_core *core = seed_all(env, sql_of(resume_row("tmdb:1", 600000, DAY), NULL));
    CHECK_ROWS(core, "Continue Watching | Recently Added Movies");
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    uint64_t r0 = model(core)->revision;
    press(core, BS_ACTION_FIRST); /* already there: nothing changes */
    CHECK(model(core)->revision == r0);
    press(core, BS_ACTION_LAST);
    CHECK_STR(focused_line(core, 0), "New C");
    press(core, BS_ACTION_UP);
    CHECK_STR(focused_row_title(core), "Continue Watching");
    press(core, BS_ACTION_LAST); /* a one-card row: nothing to move */
    CHECK_STR(focused_line(core, 0), "Paused");
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_line(core, 0), "New C"); /* the row kept its position */
    press(core, BS_ACTION_FIRST);
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    CHECK_STR(focused_line(core, 0), "New A");
    CHECK(!model(core)->rail.focused);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    test_env_free(env);
}

/* The wheel (Windows ticket 46): down and up move between the rows, a row
 * a notch, clamped at the first and last. The rows slide up under a still
 * pointer as focus goes down (the focused row sits at the top), so each
 * notch arrives with the pointer over the row below the focused one, or
 * over nothing below the last; that used to pull focus down whichever way
 * the wheel turned. */
static void wheel_y(bs_core *core, int section, float dy)
{
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = section, .item = 0},
                                           .wheel_y = dy});
}
static void wheel_x(bs_core *core, int section, float dx)
{
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL, .target = {.section = section, .item = 0},
                                           .wheel_x = dx});
}

static void test_the_wheel_moves_between_the_rows_both_ways(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "Paused", OLD), a_movie(2, "New A", days_ago(1)), a_movie(3, "New B", days_ago(2))};
    fake_series series[] = {a_series(10, "Next", 3, OLD), a_series(20, "Fresh", 2, days_ago(1))};
    start(env, movies, 3, series, 2);
    bs_core *core = seed_all(env, sql_of(resume_row("tmdb:1", 600000, DAY), watched_row(ep_key(10, 1), DAY), NULL));
    CHECK_ROWS(core, "Continue Watching | Next Up | Recently Added Episodes | Recently Added Movies");
    /* The pointer rests over Next Up, focused by hover; it slides to the top. */
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_MOVED, .target = {.section = 1, .item = 0}});
    CHECK_STR(focused_row_title(core), "Next Up");
    wheel_y(core, 2, -1);
    CHECK_STR(focused_row_title(core), "Recently Added Episodes");
    wheel_y(core, 3, -1);
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    wheel_y(core, BS_TARGET_NONE, -1); /* the last row: stays */
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    wheel_y(core, BS_TARGET_NONE, 1);
    CHECK_STR(focused_row_title(core), "Recently Added Episodes");
    wheel_y(core, 3, 1);
    CHECK_STR(focused_row_title(core), "Next Up");
    wheel_y(core, 2, 1);
    CHECK_STR(focused_row_title(core), "Continue Watching");
    wheel_y(core, 1, 1); /* the first row: stays */
    CHECK_STR(focused_row_title(core), "Continue Watching");
    CHECK(!model(core)->rail.focused);
    /* With the pointer still, a key moved focus: the wheel goes on from
     * there, a row at a time, not to the row under the pointer. */
    press(core, BS_ACTION_DOWN);
    CHECK_STR(focused_row_title(core), "Next Up");
    wheel_y(core, 3, -1);
    CHECK_STR(focused_row_title(core), "Recently Added Episodes");
    wheel_y(core, 3, -2);
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    wheel_y(core, 3, 2);
    CHECK_STR(focused_row_title(core), "Next Up");
    /* Sideways (a tilt wheel, a touchpad) moves along the focused row, and
     * stops at its first card rather than going on to the rail. */
    wheel_y(core, 3, -2);
    CHECK_STR(focused_row_title(core), "Recently Added Movies");
    wheel_x(core, 2, 1);
    CHECK_STR(focused_line(core, 0), "New B");
    wheel_x(core, 2, -1);
    CHECK_STR(focused_line(core, 0), "New A");
    wheel_x(core, 2, -1);
    CHECK_STR(focused_line(core, 0), "New A");
    CHECK(!model(core)->rail.focused);
    test_env_free(env);
}

/* ---- The information area ----------------------------------------------------------- */

static void test_the_information_area_follows_focus(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {{.tmdb = 1, .title = "Movie", .year = 2019, .file = "/m.mkv", .date_added = days_ago(1),
                            .fanart = "mf", .clearlogo = "ml"}};
    fake_series series[] = {a_series(10, "Show", 2, days_ago(2))};
    start(env, movies, 1, series, 1);
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(10, 1), DAY), NULL));
    const bs_model_info *info = &model(core)->info;
    CHECK(info->present);
    CHECK_STR(info->title, "Show"); /* Next Up first */
    CHECK_INT(info->subject.kind, BS_SUBJECT_EPISODE);
    CHECK_INT(info->year, 2025);
    CHECK_INT(info->runtime_min, 50);
    CHECK(info->images[BS_IMAGE_FANART] != NULL);
    char *show_fanart = bs_xstrdup(info->images[BS_IMAGE_FANART]);
    press(core, BS_ACTION_DOWN);
    info = &model(core)->info;
    CHECK_STR(info->title, "Movie");
    CHECK_INT(info->subject.kind, BS_SUBJECT_MOVIE);
    CHECK_INT(info->year, 2019);
    CHECK(info->images[BS_IMAGE_CLEARLOGO] != NULL);
    CHECK(info->images[BS_IMAGE_FANART] && strcmp(info->images[BS_IMAGE_FANART], show_fanart) != 0);
    free(show_fanart);
    test_env_free(env);
}

/* ---- What Select does ------------------------------------------------------------------ */

static void test_select_on_a_recently_added_episode_opens_its_series_page_on_it(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 4, OLD)};
    ep_of(&series[0], 3)->date_added = days_ago(1);
    ep_of(&series[0], 4)->date_added = days_ago(1);
    bs_core *core = start(env, NULL, 0, series, 1);
    CHECK_ROW(core, "Recently Added Episodes", "Show / S1·E3 · Ep 3");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    CHECK_STR(bs_model_top(model(core))->subject.key, series_key(10));
    const bs_model_item *it = bs_model_focused(model(core));
    CHECK(it && it->subject.key && strcmp(it->subject.key, ep_key(10, 3)) == 0);
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_STR(focused_row_title(core), "Recently Added Episodes");
    test_env_free(env);
}

static void test_select_on_a_recently_added_movie_opens_its_page(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(7, "Fresh", days_ago(1))};
    bs_core *core = start(env, movies, 1, NULL, 0);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    CHECK_STR(bs_model_top(model(core))->subject.key, "tmdb:7");
    test_env_free(env);
}

static void test_select_on_continue_watching_resumes_at_once(void)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config, env->share_dir);
    test_env_load_config(env, toml);
    free(toml);
    test_env_write(env, "share/x.mkv", "not really a video", 0644);
    fake_movie movies[] = {a_movie(1, "Alien", OLD)};
    bs_core *core = start(env, movies, 1, NULL, 0);
    /* Make a Resume Point by playing: Movies grid, its page, Play, 10 min, Back. */
    test_open_section(core, BS_RAIL_MOVIES);
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_SELECT);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = 3000});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = 600});
    press(core, BS_ACTION_BACK); /* "Stop watching?" */
    ANSWER_STOP(core);           /* stop */
    press(core, BS_ACTION_BACK); /* the grid */
    test_open_section(core, BS_RAIL_HOME);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_ROW(core, "Continue Watching", "Alien");
    size_t loads = fake_player_count(&env->player, "load ");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_INT(fake_player_count(&env->player, "load "), loads + 1);
    CHECK_CONTAINS(fake_player_last(&env->player, "load "), "start=595"); /* 5 s back */
    test_env_free(env);
}

static void test_select_on_an_episode_card_hands_it_to_playback(void)
{
    /* Episode playback is ticket 14's (test_autoplay.c): Select hands the
     * Next Up Episode to the Playback Controller, and Back comes home. */
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, OLD)};
    start(env, NULL, 0, series, 1);
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(10, 1), DAY), NULL));
    CHECK_STR(focused_row_title(core), "Next Up");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    CHECK_STR(bs_core_model(core)->playback.subject.key, ep_key(10, 2));
    press(core, BS_ACTION_BACK);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_STR(focused_row_title(core), "Next Up");
    test_env_free(env);
}

/* ---- Data changes ----------------------------------------------------------------------- */

static void test_a_mark_updates_home_and_keeps_focus_on_the_card(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "A", days_ago(1)), a_movie(2, "B", days_ago(2)), a_movie(3, "C", days_ago(3))};
    bs_core *core = start(env, movies, 3, NULL, 0);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core, 0), "B");
    /* Mark A watched from its page; back on Home, B keeps focus. */
    press(core, BS_ACTION_LEFT);
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_movie_page);
    press(core, BS_ACTION_RIGHT); /* Mark watched */
    press(core, BS_ACTION_SELECT);
    press(core, BS_ACTION_BACK);
    CHECK_ROW(core, "Recently Added Movies", "B | C");
    CHECK_STR(focused_line(core, 0), "B");
    test_env_free(env);
}

static char log_buf[4096];

static void capture(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self, (void)module;
    size_t n = strlen(log_buf);
    if (level <= BS_LOG_ERROR)
        snprintf(log_buf + n, sizeof log_buf - n, "%s\n", message);
}

static void test_a_failed_home_load_keeps_the_rows_it_had(void)
{
    test_env *env = test_env_new();
    fake_movie movies[] = {a_movie(1, "A", days_ago(1)), a_movie(2, "B", days_ago(2))};
    fake_series series[] = {a_series(10, "Show", 2, days_ago(1))};
    bs_core *core = start(env, movies, 2, series, 1);
    CHECK_ROW(core, "Recently Added Episodes", "Show / S1·E1 · Ep 1");
    CHECK_ROW(core, "Recently Added Movies", "A | B");
    /* Home's Series statement fails: series_state is gone under it. */
    char *path = bs_dirs_state_db(&env->dirs);
    sqlite3 *db = NULL;
    CHECK(sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK);
    free(path);
    CHECK(sqlite3_exec(db, "ALTER TABLE series_state RENAME TO series_state_gone", NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(db);
    log_buf[0] = 0;
    bs_log_set_sink(capture, NULL);
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    bs_log_set_sink(NULL, NULL);
    CHECK_CONTAINS(log_buf, "Home Series query failed");
    CHECK_ROWS(core, "Recently Added Episodes | Recently Added Movies");
    CHECK_ROW(core, "Recently Added Episodes", "Show / S1·E1 · Ep 1");
    CHECK_ROW(core, "Recently Added Movies", "A | B");
    CHECK_STR(focused_line(core, 0), "Show");
    test_env_free(env);
}

/* ---- Back from playback (CS-1) ---------------------------------------------------- */

/* The Menu on the focused card, then its entry `label`. */
static bool menu_choose(bs_core *core, const char *label)
{
    press(core, BS_ACTION_MENU);
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    for (size_t i = 0; entries && i < entries->item_count; i++)
        if (strcmp(entries->items[i].lines[0], label) == 0) {
            press_n(core, BS_ACTION_DOWN, (int)i);
            press(core, BS_ACTION_SELECT);
            return true;
        }
    press(core, BS_ACTION_BACK);
    return false;
}

/* Next Up "Alpha | Beta | Gamma", each at its Episode 2 (Episode 1 watched
 * 1, 2 and 3 days ago), every Episode with a file to play. */
static bs_core *start_next_up(test_env *env)
{
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/tv\"\nto = \"%s\"\n[playback]\nauto_play = false\n",
                              test_minimal_config, env->share_dir);
    test_env_load_config(env, toml);
    free(toml);
    static fake_series series[3];
    series[0] = a_series(11, "Alpha", 4, OLD);
    series[1] = a_series(12, "Beta", 4, OLD);
    series[2] = a_series(13, "Gamma", 4, OLD);
    for (size_t s = 0; s < 3; s++)
        for (int n = 1; n <= 4; n++) {
            char *rel = bs_xasprintf("share/%s/S01E%02d.mkv", series[s].title, n);
            test_env_write(env, rel, "not really a video", 0644);
            free(rel);
        }
    start(env, NULL, 0, series, 3);
    bs_core *core = seed_all(env, sql_of(watched_row(ep_key(11, 1), DAY), watched_row(ep_key(12, 1), 2 * DAY),
                                         watched_row(ep_key(13, 1), 3 * DAY), NULL));
    CHECK_ROW(core, "Next Up", "Alpha / S1·E2 · Ep 2 | Beta / S1·E2 · Ep 2 | Gamma / S1·E2 · Ep 2");
    return core;
}

/* Plays the focused card to `to_s` of `duration_s` seconds, then
 * Back and "Stop watching?" answered stop. */
static void play_and_stop(test_env *env, bs_core *core, int duration_s, int to_s)
{
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_playback);
    fake_clock_advance(&env->clock, 60000);
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_DURATION, .number = duration_s});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = to_s});
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_PERCENT_POS, .number = 100.0 * to_s / duration_s});
    press(core, BS_ACTION_BACK);
    ANSWER_STOP(core);
    CHECK_INT(top_kind(core), BS_SCREEN_home);
}

static void test_back_from_watching_a_next_up_card_the_row_is_in_its_real_order(void)
{
    /* Home was hidden while it played (ticket 17): nothing to hold. Beta's
     * next Episode comes first, and focus follows Beta to it. */
    test_env *env = test_env_new();
    bs_core *core = start_next_up(env);
    press(core, BS_ACTION_RIGHT);
    CHECK_STR(focused_line(core, 0), "Beta");
    play_and_stop(env, core, 2700, 2650);
    CHECK_ROW(core, "Next Up", "Beta / S1·E3 · Ep 3 | Alpha / S1·E2 · Ep 2 | Gamma / S1·E2 · Ep 2");
    CHECK_STR(focused_row_title(core), "Next Up");
    CHECK_STR(focused_line(core, 0), "Beta");
    CHECK_STR(focused_line(core, 1), "S1·E3 · Ep 3");
    test_env_free(env);
}

static void test_back_from_resuming_a_continue_watching_card_the_row_is_in_its_real_order(void)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config, env->share_dir);
    test_env_load_config(env, toml);
    free(toml);
    test_env_write(env, "share/x.mkv", "not really a video", 0644);
    fake_movie movies[] = {a_movie(1, "A", OLD), a_movie(2, "B", OLD), a_movie(3, "C", OLD)};
    start(env, movies, 3, NULL, 0);
    bs_core *core = seed_all(env, sql_of(resume_row("tmdb:1", 600000, 3 * DAY), resume_row("tmdb:2", 600000, 2 * DAY),
                                         resume_row("tmdb:3", 600000, DAY), NULL));
    CHECK_ROW(core, "Continue Watching", "C | B | A");
    press_n(core, BS_ACTION_RIGHT, 2);
    CHECK_STR(focused_line(core, 0), "A");
    play_and_stop(env, core, 3000, 900);
    CHECK_ROW(core, "Continue Watching", "A | C | B");
    CHECK_STR(focused_row_title(core), "Continue Watching");
    CHECK_STR(focused_line(core, 0), "A");
    test_env_free(env);
}

static void test_mark_watched_on_a_next_up_card_puts_the_next_episode_in_its_place(void)
{
    /* Home is on screen under the Menu: the row holds (ticket 17), and the
     * Series' next Episode takes the marked card's place and focus. */
    test_env *env = test_env_new();
    bs_core *core = start_next_up(env);
    press(core, BS_ACTION_RIGHT);
    CHECK(menu_choose(core, "Mark watched"));
    CHECK_INT(top_kind(core), BS_SCREEN_home);
    CHECK_ROW(core, "Next Up", "Alpha / S1·E2 · Ep 2 | Beta / S1·E3 · Ep 3 | Gamma / S1·E2 · Ep 2");
    CHECK_STR(focused_line(core, 0), "Beta");
    CHECK_STR(focused_line(core, 1), "S1·E3 · Ep 3");
    test_env_free(env);
}

int main(void)
{
    RUN(test_home_is_the_start_screen_with_focus_on_the_first_card);
    RUN(test_an_empty_library_says_so_with_focus_on_the_rail);
    RUN(test_all_rows_empty_says_pick_something_with_focus_on_the_rail);
    RUN(test_continue_watching_has_partly_watched_movies_most_recent_first);
    RUN(test_continue_watching_has_one_episode_per_series_its_most_recently_played);
    RUN(test_a_series_leaves_continue_watching_once_a_later_episode_is_watched_after);
    RUN(test_an_ignored_series_stays_in_continue_watching);
    RUN(test_a_multi_episode_file_shows_as_its_first_episode);
    RUN(test_next_up_is_the_episode_after_the_furthest_watched);
    RUN(test_next_up_qualifies_within_6_months_of_the_last_activity);
    RUN(test_next_up_follow_state_and_new_episodes_after_being_caught_up);
    RUN(test_a_next_up_episode_without_a_file_never_skips_ahead_to_the_next);
    RUN(test_next_up_orders_by_the_latest_activity_or_arrival);
    RUN(test_recently_added_movies_cover_30_days_unwatched_newest_first);
    RUN(test_recently_added_episodes_one_card_per_series_with_more_badge);
    RUN(test_rows_never_repeat_a_series_or_movie);
    RUN(test_each_row_is_capped_at_20);
    RUN(test_the_rows_come_in_order_and_up_down_move_between_them);
    RUN(test_first_and_last_go_to_the_ends_of_the_focused_row);
    RUN(test_the_wheel_moves_between_the_rows_both_ways);
    RUN(test_the_information_area_follows_focus);
    RUN(test_select_on_a_recently_added_episode_opens_its_series_page_on_it);
    RUN(test_select_on_a_recently_added_movie_opens_its_page);
    RUN(test_select_on_continue_watching_resumes_at_once);
    RUN(test_select_on_an_episode_card_hands_it_to_playback);
    RUN(test_a_mark_updates_home_and_keeps_focus_on_the_card);
    RUN(test_a_failed_home_load_keeps_the_rows_it_had);
    RUN(test_back_from_watching_a_next_up_card_the_row_is_in_its_real_order);
    RUN(test_back_from_resuming_a_continue_watching_card_the_row_is_in_its_real_order);
    RUN(test_mark_watched_on_a_next_up_card_puts_the_next_episode_in_its_place);
    RUN(test_home_rows_carry_a_stable_row_id);
    return test_report();
}
