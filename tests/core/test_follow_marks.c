/* Follow State, bulk marks and Missing cards (ticket 16): the Menu rows
 * Follow / Ignore / Back to automatic on Series and Episode cards and the
 * Series page, what they do to Next Up and Recently Added, S1·E1 for an
 * unstarted Followed Series, Mark Season / Series watched and unwatched
 * (Episodes with a file only, activity), and the Missing card against the
 * grace period. Actions in; the Screen Model and state.db out. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/core_internal.h"
#include "core/tunables.h"
#include "series_helpers.h"

#define NOW 1794182400000LL /* the fake Clock's wall time, 2026-11-09T00:00:00Z */
#define DAY (24LL * 60 * 60 * 1000)
#define OLD "2026-01-01T00:00:00Z"

static const char *iso(int64_t ms)
{
    static char pool[64][32];
    static size_t next;
    char *out = pool[next++ % 64];
    struct tm tm;
    bs_gmtime(ms / 1000, &tm);
    strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return out;
}
static const char *days_ago(double days) { return iso(NOW - (int64_t)(days * DAY)); }

static const char *series_key(long long tvdb)
{
    static char pool[32][32];
    static size_t next;
    char *out = pool[next++ % 32];
    snprintf(out, 32, "tvdb:%lld", tvdb);
    return out;
}
static const char *ep_key(long long tvdb, int n)
{
    static char pool[64][48];
    static size_t next;
    char *out = pool[next++ % 64];
    snprintf(out, 48, "tvdb:%lld:ep:%lld", tvdb, tvdb * 100 + n);
    return out;
}

/* A Series of `count` Season 1 Episodes, each with its own file added at `added`. */
static fake_episode ep_pool[256];
static size_t ep_used;
static fake_series a_series(long long tvdb, const char *title, int count, const char *added)
{
    fake_episode *eps = &ep_pool[ep_used];
    ep_used += (size_t)count;
    for (int i = 0; i < count; i++)
        eps[i] = (fake_episode){1, i + 1, tvdb * 100 + i + 1, NULL, "2025-01-01T02:00:00Z", tvdb * 100 + i + 1, added, 50};
    return (fake_series){.tvdb = tvdb, .title = title, .year = 2025, .poster = "p", .fanart = "f", .episodes = eps,
                         .episode_count = (size_t)count};
}
static fake_episode *ep_of(const fake_series *s, int number) { return (fake_episode *)&s->episodes[number - 1]; }

static void run_sql(test_env *env, const char *sql)
{
    sqlite3 *db = open_db(bs_dirs_state_db(&env->dirs), SQLITE_OPEN_READWRITE);
    char *error = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &error) != SQLITE_OK) {
        fprintf(stderr, "sql: %s\n%s\n", error, sql);
        sqlite3_free(error);
        CHECK(!"sql failed");
    }
    sqlite3_close(db);
}

/* Starts the core over `series`, then writes `sql` to state.db and restarts. */
static bs_core *start_seeded(test_env *env, const fake_series *series, size_t count, const char *sql)
{
    bs_core *core = start_with_series(env, series, count);
    if (sql && *sql) {
        test_env_stop(env);
        run_sql(env, sql);
        core = test_env_start(env);
        bs_core_tick(core);
    }
    return core;
}

static char *fmt_sql(const char *fmt, ...) BS_PRINTF(1, 2);
static char *fmt_sql(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *out = bs_xvasprintf(fmt, ap);
    va_end(ap);
    return out;
}

/* ---- Reading Home and the Menu ---------------------------------------------------- */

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
        char *next = it->lines[1] ? bs_xasprintf("%s%s%s / %s", out, i ? " | " : "", it->lines[0], it->lines[1])
                                  : bs_xasprintf("%s%s%s", out, i ? " | " : "", it->lines[0]);
        free(out);
        out = next;
    }
    return out;
}

#define CHECK_ROW(core, title, expected)    \
    do {                                    \
        char *c_ = cards_of((core), (title)); \
        CHECK_STR(c_, (expected));          \
        free(c_);                           \
    } while (0)

/* Moves focus on Home to the card whose first line is `line0` in row `title`. */
static bool focus_card(bs_core *core, const char *title, const char *line0)
{
    const bs_model_section *s = home_row(core, title);
    int target = -1;
    for (size_t i = 0; s && i < s->item_count; i++)
        if (strcmp(s->items[i].lines[0], line0) == 0)
            target = (int)i;
    if (target < 0)
        return false;
    for (int guard = 0; guard < 10; guard++) {
        const bs_screen_model *m = model(core);
        if (m->focus.section >= 0 && m->sections[m->focus.section].title &&
            strcmp(m->sections[m->focus.section].title, title) == 0)
            break;
        int cur = m->focus.section, want = (int)(s - m->sections);
        press(core, cur > want ? BS_ACTION_UP : BS_ACTION_DOWN);
    }
    s = home_row(core, title);
    for (int guard = 0; guard < 40 && model(core)->focus.item != target; guard++)
        press(core, model(core)->focus.item > target ? BS_ACTION_LEFT : BS_ACTION_RIGHT);
    return model(core)->focus.item == target;
}

/* The labels the Menu offers on the focused item, joined with " | " ("" = no Menu). */
static char *menu_labels(bs_core *core)
{
    press(core, BS_ACTION_MENU);
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    char *out = bs_xstrdup("");
    for (size_t i = 0; entries && i < entries->item_count; i++) {
        char *next = bs_xasprintf("%s%s%s", out, i ? " | " : "", entries->items[i].lines[0]);
        free(out);
        out = next;
    }
    if (entries)
        press(core, BS_ACTION_BACK);
    return out;
}

#define CHECK_MENU(core, expected)            \
    do {                                      \
        char *m_ = menu_labels(core);         \
        CHECK_STR(m_, (expected));            \
        free(m_);                             \
    } while (0)

static const char *page_tag(bs_core *core)
{
    const bs_screen_model *m = model(core);
    return m->info.present ? m->info.tag : NULL;
}

static int64_t activity_of(test_env *env, const char *series)
{
    return state_int(env, "SELECT last_activity_ms FROM series_state WHERE key = ?1", series);
}

/* ---- Follow State ---------------------------------------------------------------------- */

static void test_follow_ignore_and_back_to_automatic_change_next_up_and_recently_added(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, days_ago(1)), a_series(20, "Other", 3, days_ago(1))};
    bs_core *core = start_with_series(env, series, 2);
    CHECK_ROW(core, "Recently Added Episodes", "Other / S1·E1 · Episode 1 | Show / S1·E1 · Episode 1");
    CHECK(home_row(core, "Next Up") == NULL);

    /* Following an unstarted Series lines up S1·E1 in Next Up. */
    CHECK(focus_card(core, "Recently Added Episodes", "Show"));
    CHECK(menu_choose(core, "Follow"));
    CHECK_ROW(core, "Next Up", "Show / S1·E1 · Episode 1");
    CHECK_ROW(core, "Recently Added Episodes", "Other / S1·E1 · Episode 1");
    CHECK_INT(state_int(env, "SELECT 1 FROM series_state WHERE key = ?1 AND follow_state = 'following'",
                        series_key(10)), 1);

    /* Ignored is in neither. */
    CHECK(focus_card(core, "Next Up", "Show"));
    CHECK(menu_choose(core, "Ignore"));
    CHECK(home_row(core, "Next Up") == NULL);
    CHECK_ROW(core, "Recently Added Episodes", "Other / S1·E1 · Episode 1");

    test_env_free(env);
}

static void test_back_to_automatic_returns_the_series_to_recently_added(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, days_ago(1)), a_series(20, "Other", 3, days_ago(1))};
    bs_core *core = start_seeded(env, series, 2,
                                 "INSERT INTO series_state (key, follow_state) VALUES ('tvdb:10', 'ignored');");
    CHECK_ROW(core, "Recently Added Episodes", "Other / S1·E1 · Episode 1");
    /* Open Show's page from the Series grid and use the page's Menu. */
    CHECK(open_series(core, series_key(10)));
    CHECK_STR(page_tag(core), "Ignored");
    press(core, BS_ACTION_DOWN); /* the Season tabs: their Menu is the Series' */
    CHECK(menu_choose(core, "Back to automatic"));
    CHECK(page_tag(core) == NULL);
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_BACK);
    test_open_section(core, BS_RAIL_HOME);
    CHECK_ROW(core, "Recently Added Episodes", "Other / S1·E1 · Episode 1 | Show / S1·E1 · Episode 1");
    test_env_free(env);
}

static void test_the_menu_offers_each_follow_row_only_when_it_changes_something(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, OLD)};
    bs_core *core = start_with_series(env, series, 1);
    open_series_grid(core);
    CHECK_MENU(core, "Mark Series watched | Follow | Ignore | Sort and filter (header above the grid)");
    CHECK(menu_choose(core, "Follow"));
    CHECK_MENU(core, "Mark Series watched | Ignore | Back to automatic | Sort and filter (header above the grid)");
    CHECK(menu_choose(core, "Ignore"));
    CHECK_MENU(core, "Mark Series watched | Follow | Back to automatic | Sort and filter (header above the grid)");
    CHECK(menu_choose(core, "Back to automatic"));
    CHECK_MENU(core, "Mark Series watched | Follow | Ignore | Sort and filter (header above the grid)");
    test_env_free(env);
}

static void test_the_series_page_menu_sets_the_follow_state_and_shows_its_tag(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, OLD)};
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, series_key(10)));
    CHECK(page_tag(core) == NULL);
    press(core, BS_ACTION_DOWN);
    CHECK_MENU(core, "Mark Season watched | Mark Series watched | Follow | Ignore");
    CHECK(menu_choose(core, "Follow"));
    CHECK_STR(page_tag(core), "Following");
    CHECK(menu_choose(core, "Ignore"));
    CHECK_STR(page_tag(core), "Ignored");
    /* The main button's Menu (an Episode's) has the Follow rows too, and it survives a restart. */
    core = restart(env);
    CHECK(open_series(core, series_key(10)));
    CHECK_STR(page_tag(core), "Ignored");
    CHECK_MENU(core, "Mark watched | Mark Series watched | Follow | Back to automatic");
    test_env_free(env);
}

static void test_an_ignored_series_stays_in_continue_watching_and_the_grid(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, OLD)};
    char *sql = fmt_sql("INSERT INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms)"
                        " VALUES ('%s', 0, 60000, 3000000, %lld);",
                        ep_key(10, 1), (long long)(NOW - DAY));
    bs_core *core = start_seeded(env, series, 1, sql);
    free(sql);
    CHECK_ROW(core, "Continue Watching", "Show / S1·E1 · Episode 1");
    CHECK(focus_card(core, "Continue Watching", "Show"));
    /* A Home card is an Episode: its Menu has the Follow rows too. */
    CHECK(menu_choose(core, "Ignore"));
    CHECK_ROW(core, "Continue Watching", "Show / S1·E1 · Episode 1");
    open_series_grid(core);
    CHECK(grid_item(core, series_key(10)) != NULL);
    test_env_free(env);
}

/* ---- Bulk marks ------------------------------------------------------------------------ */

/* Season 1: E1-E3 with files, E4 without (aired). Season 2: E1 with a file, E2 without. */
static fake_series two_seasons(void)
{
    fake_series s = a_series(10, "Show", 6, OLD);
    ep_of(&s, 4)->file = 0;
    ep_of(&s, 5)->season = 2;
    ep_of(&s, 5)->number = 1;
    ep_of(&s, 6)->season = 2;
    ep_of(&s, 6)->number = 2;
    ep_of(&s, 6)->file = 0;
    return s;
}

static void test_season_marks_cover_only_the_seasons_episodes_with_a_file(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {two_seasons()};
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, series_key(10)));
    press(core, BS_ACTION_DOWN); /* the Season tabs */
    press(core, BS_ACTION_RIGHT); /* Season 2 */
    CHECK_MENU(core, "Mark Season watched | Mark Series watched | Follow | Ignore");
    CHECK(menu_choose(core, "Mark Season watched"));
    CHECK_INT(watched_of(env, ep_key(10, 5)), 1);
    CHECK_INT(watched_of(env, ep_key(10, 6)), NO_ROW); /* no file: untouched */
    CHECK_INT(watched_of(env, ep_key(10, 1)), NO_ROW); /* other Season */
    CHECK_INT(activity_of(env, series_key(10)), NOW);  /* watching is activity */
    CHECK_MENU(core, "Mark Season unwatched | Mark Series watched | Mark Series unwatched | Follow | Ignore");
    CHECK(menu_choose(core, "Mark Season unwatched"));
    CHECK_INT(watched_of(env, ep_key(10, 5)), 0);
    CHECK_INT(watched_of(env, ep_key(10, 6)), NO_ROW);
    test_env_free(env);
}

static void test_series_marks_cover_every_season_but_only_episodes_with_a_file(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {two_seasons()};
    bs_core *core = start_with_series(env, series, 1);
    CHECK(open_series(core, series_key(10)));
    press(core, BS_ACTION_DOWN);
    CHECK(menu_choose(core, "Mark Series watched"));
    for (int n = 1; n <= 3; n++)
        CHECK_INT(watched_of(env, ep_key(10, n)), 1);
    CHECK_INT(watched_of(env, ep_key(10, 5)), 1);
    CHECK_INT(watched_of(env, ep_key(10, 4)), NO_ROW);
    CHECK_INT(watched_of(env, ep_key(10, 6)), NO_ROW);
    CHECK_INT(activity_of(env, series_key(10)), NOW);
    CHECK(menu_choose(core, "Mark Series unwatched"));
    for (int n = 1; n <= 5; n++)
        if (n != 4)
            CHECK_INT(watched_of(env, ep_key(10, n)), 0);
    CHECK_INT(watched_of(env, ep_key(10, 4)), NO_ROW);
    test_env_free(env);
}

static void test_marking_a_series_unwatched_clears_its_activity_and_leaves_next_up(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, OLD), a_series(20, "Other", 3, OLD)};
    char *sql = fmt_sql("INSERT INTO watch_state (key, watched, last_played_ms, watched_at_ms) VALUES ('%s', 1, %lld, %lld);"
                        "INSERT INTO series_state (key, last_activity_ms) VALUES ('tvdb:10', %lld);"
                        "INSERT INTO watch_state (key, watched, last_played_ms, watched_at_ms) VALUES ('%s', 1, %lld, %lld);"
                        "INSERT INTO series_state (key, last_activity_ms) VALUES ('tvdb:20', %lld);",
                        ep_key(10, 1), (long long)(NOW - DAY), (long long)(NOW - DAY), (long long)(NOW - DAY),
                        ep_key(20, 1), (long long)(NOW - DAY), (long long)(NOW - DAY), (long long)(NOW - DAY));
    bs_core *core = start_seeded(env, series, 2, sql);
    free(sql);
    CHECK_ROW(core, "Next Up", "Other / S1·E2 · Episode 2 | Show / S1·E2 · Episode 2");
    CHECK(open_series(core, series_key(10)));
    press(core, BS_ACTION_DOWN);
    CHECK(menu_choose(core, "Mark Series unwatched"));
    CHECK_INT(activity_of(env, series_key(10)), -1);
    CHECK_INT(activity_of(env, series_key(20)), NOW - DAY); /* only that Series */
    press(core, BS_ACTION_BACK);
    press(core, BS_ACTION_BACK);
    test_open_section(core, BS_RAIL_HOME);
    CHECK_ROW(core, "Next Up", "Other / S1·E2 · Episode 2");
    test_env_free(env);
}

/* The focused Menu row's label. */
static const char *menu_focused(bs_core *core)
{
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    int at = model(core)->overlay.focus.item;
    return entries && at >= 0 && (size_t)at < entries->item_count ? entries->items[at].lines[0] : NULL;
}

/* Codex R2S1: a sync while the Menu is open adds "Mark Season watched" and
 * "Mark Series watched" above Follow; focus stays on Follow, and OK
 * follows the Series instead of marking it watched. */
static void test_a_sync_under_an_open_menu_keeps_focus_on_the_same_command(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(10, "Show", 3, OLD)};
    char *sql = bs_xstrdup("");
    for (int n = 1; n <= 3; n++) {
        char *next = fmt_sql("%sINSERT INTO watch_state (key, watched, last_played_ms, watched_at_ms)"
                             " VALUES ('%s', 1, %lld, %lld);",
                             sql, ep_key(10, n), (long long)(NOW - DAY), (long long)(NOW - DAY));
        free(sql);
        sql = next;
    }
    bs_core *core = start_seeded(env, series, 1, sql);
    free(sql);
    CHECK(open_series(core, series_key(10)));
    press(core, BS_ACTION_DOWN); /* the Season tab */
    press(core, BS_ACTION_MENU);
    for (int guard = 0; guard < 8 && menu_focused(core) && strcmp(menu_focused(core), "Follow") != 0; guard++)
        press(core, BS_ACTION_DOWN);
    CHECK_STR(menu_focused(core), "Follow");
    /* Sonarr gains S1·E4 with a file, and the sync lands under the Menu. */
    fake_series grown[] = {a_series(10, "Show", 4, OLD)};
    fake_sonarr_serve(&env->http, grown, 1);
    bs_core_refresh_catalog(core);
    for (int i = 0; i < 4; i++)
        bs_core_tick(core);
    CHECK(top_kind(core) == BS_SCREEN_menu);
    CHECK_STR(menu_focused(core), "Follow");
    press(core, BS_ACTION_SELECT);
    CHECK_STR(page_tag(core), "Following");
    CHECK_INT(watched_of(env, ep_key(10, 4)), NO_ROW); /* no Watch State written */
    for (int n = 1; n <= 3; n++)
        CHECK_INT(watched_of(env, ep_key(10, n)), 1);
    test_env_free(env);
}

/* ---- Missing cards -------------------------------------------------------------------- */

#define GRACE (3 * DAY)

/* "Gap": E1 watched yesterday, E2 without a file that aired at `air`. */
static bs_core *start_gap(test_env *env, const char *toml, const char *air)
{
    if (toml)
        test_env_load_config(env, toml);
    fake_series series[] = {a_series(10, "Gap", 3, OLD)};
    ep_of(&series[0], 2)->file = 0;
    ep_of(&series[0], 2)->air = air;
    char *sql = fmt_sql("INSERT INTO watch_state (key, watched, last_played_ms, watched_at_ms) VALUES ('%s', 1, %lld, %lld);",
                        ep_key(10, 1), (long long)(NOW - DAY), (long long)(NOW - DAY));
    static fake_series keep[1];
    keep[0] = series[0];
    bs_core *core = start_seeded(env, keep, 1, sql);
    free(sql);
    return core;
}

static void test_a_missing_card_waits_for_the_grace_period_to_the_second(void)
{
    /* Aired exactly 3 d ago: the grace period is not over. */
    test_env *env = test_env_new();
    bs_core *core = start_gap(env, NULL, iso(NOW - GRACE));
    CHECK(home_row(core, "Next Up") == NULL);
    test_env_free(env);

    /* One second more: the Missing card. */
    env = test_env_new();
    core = start_gap(env, NULL, iso(NOW - GRACE - 1000));
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    const bs_model_item *card = bs_model_focused(model(core));
    CHECK(card != NULL && card->card == BS_CARD_MISSING);
    test_env_free(env);
}

static void test_a_missing_card_appears_as_the_clock_passes_the_grace_period(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_gap(env, NULL, iso(NOW - GRACE + 5000));
    CHECK(home_row(core, "Next Up") == NULL);
    fake_clock_advance(&env->clock, 5000); /* exactly at the boundary */
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    CHECK(home_row(core, "Next Up") == NULL);
    fake_clock_advance(&env->clock, 1);
    bs_core_data_changed(core, BS_CHANGE_TITLES);
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    test_env_free(env);
}

static void test_the_missing_grace_period_comes_from_the_config(void)
{
    test_env *env = test_env_new();
    char *toml = bs_xasprintf("missing_grace = \"12h\"\n%s", test_minimal_config);
    bs_core *core = start_gap(env, toml, iso(NOW - DAY / 2 - 1000));
    free(toml);
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    test_env_free(env);
}

static void test_a_not_yet_aired_or_undated_episode_leaves_the_series_out(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_gap(env, NULL, iso(NOW + DAY));
    CHECK(home_row(core, "Next Up") == NULL);
    test_env_free(env);

    env = test_env_new();
    core = start_gap(env, NULL, NULL);
    CHECK(home_row(core, "Next Up") == NULL);
    test_env_free(env);
}

/* ---- Only time passing (Codex KS01) --------------------------------------------------- */

/* Runs the Clock on by `ms` as the UI loop does (ADR 0004): it sleeps until
 * the core's next deadline, ticks it, and nothing else. Checks the core
 * never asks to be woken at the same moment over and over. */
static void run_clock(test_env *env, bs_core *core, int64_t ms)
{
    int64_t end = env->clock.monotonic_ms + ms;
    int same = 0;
    for (;;) {
        int64_t dl = bs_core_next_deadline_ms(core);
        if (dl < 0 || dl > end)
            break;
        if (dl > env->clock.monotonic_ms) {
            fake_clock_advance(&env->clock, dl - env->clock.monotonic_ms);
            same = 0;
        } else if (++same > 1000) {
            CHECK(!"the core wakes at once again and again");
            return;
        }
        bs_core_tick(core);
    }
    if (end > env->clock.monotonic_ms)
        fake_clock_advance(&env->clock, end - env->clock.monotonic_ms);
}

static void test_the_core_wakes_when_the_grace_period_ends(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_gap(env, NULL, iso(NOW - GRACE + 5000));
    test_settle(env);
    CHECK(home_row(core, "Next Up") == NULL);
    /* The first millisecond past the grace period, on the monotonic clock. */
    CHECK_INT(bs_core_next_deadline_ms(core), env->clock.monotonic_ms + 5001);
    run_clock(env, core, 5000);
    CHECK(home_row(core, "Next Up") == NULL);
    run_clock(env, core, 1);
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    /* Nothing more to wait for here: no wake at once. */
    CHECK(bs_core_next_deadline_ms(core) > env->clock.monotonic_ms);
    test_env_free(env);
}

static void test_a_missing_card_appears_with_only_the_clock_and_unchanged_syncs(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_gap(env, NULL, iso(NOW - GRACE + 60 * 60 * 1000));
    test_settle(env);
    CHECK(home_row(core, "Next Up") == NULL);
    size_t asked = fake_http_calls_to(&env->http, FAKE_SONARR_URL);
    run_clock(env, core, 60 * 60 * 1000 + 1000);
    CHECK(fake_http_calls_to(&env->http, FAKE_SONARR_URL) > asked); /* checks ran meanwhile, and changed nothing */
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    test_env_free(env);
}

static void test_a_recently_added_card_leaves_when_its_window_ends(void)
{
    test_env *env = test_env_new();
    fake_series series[] = {a_series(30, "Fresh", 1, iso(NOW - BS_RECENTLY_ADDED_WINDOW_DAYS * DAY + 60 * 60 * 1000))};
    bs_core *core = start_with_series(env, series, 1);
    test_settle(env);
    CHECK_ROW(core, "Recently Added Episodes", "Fresh / S1·E1 · Episode 1");
    run_clock(env, core, 60 * 60 * 1000);
    CHECK_ROW(core, "Recently Added Episodes", "Fresh / S1·E1 · Episode 1");
    run_clock(env, core, 1000);
    CHECK(home_row(core, "Recently Added Episodes") == NULL);
    test_env_free(env);
}

/* Hidden under another screen, Home goes stale at the boundary instead,
 * and the core doesn't keep waking for it; it is right once shown. */
static void test_home_under_another_screen_catches_up_when_shown(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_gap(env, NULL, iso(NOW - GRACE + 5000));
    test_settle(env);
    test_open_section(core, BS_RAIL_SERIES);
    run_clock(env, core, 10 * 1000); /* run_clock fails on a busy wake */
    test_open_section(core, BS_RAIL_HOME);
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    test_env_free(env);
}

static void test_ok_on_a_missing_card_opens_the_series_page_on_that_episode(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_gap(env, NULL, iso(NOW - 10 * DAY));
    CHECK_ROW(core, "Next Up", "Gap / S1·E2 missing");
    press(core, BS_ACTION_SELECT);
    CHECK_INT(top_kind(core), BS_SCREEN_series_page);
    const bs_model_item *row = bs_model_focused(model(core));
    CHECK(row != NULL && row->subject.key != NULL);
    CHECK_STR(row->subject.key, ep_key(10, 2));
    test_env_free(env);
}

int main(void)
{
    RUN(test_follow_ignore_and_back_to_automatic_change_next_up_and_recently_added);
    RUN(test_back_to_automatic_returns_the_series_to_recently_added);
    RUN(test_the_menu_offers_each_follow_row_only_when_it_changes_something);
    RUN(test_the_series_page_menu_sets_the_follow_state_and_shows_its_tag);
    RUN(test_an_ignored_series_stays_in_continue_watching_and_the_grid);
    RUN(test_season_marks_cover_only_the_seasons_episodes_with_a_file);
    RUN(test_series_marks_cover_every_season_but_only_episodes_with_a_file);
    RUN(test_marking_a_series_unwatched_clears_its_activity_and_leaves_next_up);
    RUN(test_a_sync_under_an_open_menu_keeps_focus_on_the_same_command);
    RUN(test_a_missing_card_waits_for_the_grace_period_to_the_second);
    RUN(test_a_missing_card_appears_as_the_clock_passes_the_grace_period);
    RUN(test_the_missing_grace_period_comes_from_the_config);
    RUN(test_a_not_yet_aired_or_undated_episode_leaves_the_series_out);
    RUN(test_ok_on_a_missing_card_opens_the_series_page_on_that_episode);
    RUN(test_the_core_wakes_when_the_grace_period_ends);
    RUN(test_a_missing_card_appears_with_only_the_clock_and_unchanged_syncs);
    RUN(test_a_recently_added_card_leaves_when_its_window_ends);
    RUN(test_home_under_another_screen_catches_up_when_shown);
    return test_report();
}
