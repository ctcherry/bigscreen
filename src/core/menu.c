#include "core/menu.h"

#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/screens/poster_grid.h"
#include "core/screens/screen.h"
#include "core/screens/series_page.h"
#include "core/log.h"
#include "core/store/db.h"
#include "core/store/state.h"

static bs_watch_state watch_of(const bs_core *core, const bs_subject *s)
{
    return bs_library_watch_state(bs_core_library_db(core), s->key);
}

static bool is_unwatched(const bs_core *core, const bs_subject *s) { return !watch_of(core, s).watched; }
static bool is_watched(const bs_core *core, const bs_subject *s) { return watch_of(core, s).watched; }
static bool has_resume_point(const bs_core *core, const bs_subject *s) { return watch_of(core, s).resume_ms > 0; }

static void mark_watched(bs_core *core, const bs_subject *s) { bs_core_mark_watched(core, s->key, true); }
static void mark_unwatched(bs_core *core, const bs_subject *s) { bs_core_mark_watched(core, s->key, false); }
static void play_from_start(bs_core *core, const bs_subject *s) { bs_core_play(core, s, true); }

/* Dismiss hides a Notice (the Notices page's rows) until its cause changes. */
static void dismiss_notice(bs_core *core, const bs_subject *s) { bs_core_notice_dismiss(core, s->key); }

/* Episodes: a row may stand for a multi-episode file, which counts as
 * Watched only when every Episode on it is, and is marked as one. */
static bool episode_row_watched(const bs_core *core, const bs_subject *s)
{
    sqlite3 *db = bs_core_library_db(core);
    bs_ptr_list keys;
    bs_library_episode_file_keys(db, s->key, &keys);
    bool watched = keys.count > 0;
    for (size_t i = 0; i < keys.count; i++)
        watched &= bs_library_watch_state(db, keys.items[i]).watched;
    bs_ptr_list_clear(&keys, free);
    return watched;
}

static bool episode_unwatched(const bs_core *core, const bs_subject *s) { return !episode_row_watched(core, s); }
static void mark_episode_watched(bs_core *core, const bs_subject *s) { bs_core_mark_episode_watched(core, s->key, true); }
static void mark_episode_unwatched(bs_core *core, const bs_subject *s)
{
    bs_core_mark_episode_watched(core, s->key, false);
}

/* Go to Series: offered unless that Series' page is what the Menu is over. */
static bool not_on_its_series_page(const bs_core *core, const bs_subject *s)
{
    char *series = bs_library_series_key_of(s->key);
    bool offered = series && !bs_series_page_is_for(bs_core_content_screen(core), series);
    free(series);
    return offered;
}

static void go_to_series(bs_core *core, const bs_subject *s)
{
    char *series = bs_library_series_key_of(s->key);
    if (series)
        bs_core_push_screen(core, BS_SCREEN_series_page,
                            &(bs_series_page_params){.series_key = series, .episode_key = s->key});
    free(series);
}

/* The grids' hint: sort and filter live in the header above the grid. */
static bool on_a_grid(const bs_core *core, const bs_subject *s) { return bs_poster_grid_content_is_grid(core); }
static void go_to_grid_header(bs_core *core, const bs_subject *s) { bs_poster_grid_focus_header(core); }

/* ---- Follow State and bulk marks (ticket 16) ---------------------------------------- */

/* The Series a Menu subject belongs to (malloc'd): a Series itself, a Season
 * tab ("tvdb:81189:season:2") or an Episode. */
static char *series_of(const bs_subject *s)
{
    if (s->kind == BS_SUBJECT_SERIES)
        return bs_xstrdup(s->key);
    if (s->kind == BS_SUBJECT_SEASON) {
        const char *at = strstr(s->key, ":season:");
        return at ? bs_xstrndup(s->key, (size_t)(at - s->key)) : NULL;
    }
    return bs_library_series_key_of(s->key);
}

static int season_of(const bs_subject *s)
{
    const char *at = s->kind == BS_SUBJECT_SEASON ? strstr(s->key, ":season:") : NULL;
    return at ? atoi(at + strlen(":season:")) : -1;
}

static bool follow_is(const bs_core *core, const bs_subject *s, bs_follow_state state)
{
    char *series = series_of(s);
    bool is = series && bs_library_follow_state(bs_core_library_db(core), series) == state;
    free(series);
    return is;
}

/* Each is offered only when it changes something. */
static bool can_follow(const bs_core *core, const bs_subject *s) { return !follow_is(core, s, BS_FOLLOW_FOLLOWING); }
static bool can_ignore(const bs_core *core, const bs_subject *s) { return !follow_is(core, s, BS_FOLLOW_IGNORED); }
static bool can_automatic(const bs_core *core, const bs_subject *s) { return !follow_is(core, s, BS_FOLLOW_AUTOMATIC); }
static void set_follow(bs_core *core, const bs_subject *s, bs_follow_state state)
{
    char *series = series_of(s);
    char *error = NULL;
    if (series && bs_state_set_follow(bs_core_library_db(core), series, state, &error)) {
        BS_LOG_I("core", "%s is now %s", series,
                 state == BS_FOLLOW_FOLLOWING ? "Following" : state == BS_FOLLOW_IGNORED ? "Ignored" : "Automatic");
        bs_core_data_changed(core);
    } else if (error) {
        BS_LOG_E("core", "%s", error);
    }
    free(error);
    free(series);
}
static void follow(bs_core *core, const bs_subject *s) { set_follow(core, s, BS_FOLLOW_FOLLOWING); }
static void ignore(bs_core *core, const bs_subject *s) { set_follow(core, s, BS_FOLLOW_IGNORED); }
static void back_to_automatic(bs_core *core, const bs_subject *s) { set_follow(core, s, BS_FOLLOW_AUTOMATIC); }

/* Whether any Episode with a file in `season` (-1 = the whole Series) is
 * started (`started` true: Watched or with a Resume Point) or is not Watched
 * (false). */
static bool has_file_episode(const bs_core *core, const bs_subject *s, int season, bool started)
{
    char *series = series_of(s);
    bs_library_episodes eps = {0};
    bool found = false;
    if (series && bs_library_series_episodes(bs_core_library_db(core), series, bs_core_wall_ms(core), &eps))
        for (size_t i = 0; !found && i < eps.count; i++) {
            const bs_library_episode *e = &eps.items[i];
            if (!e->file_id || (season >= 0 && e->season != season))
                continue;
            found = started ? e->watch.watched || e->watch.resume_ms > 0 : !e->watch.watched;
        }
    bs_library_episodes_clear(&eps);
    free(series);
    return found;
}
static bool season_has_unwatched(const bs_core *core, const bs_subject *s)
{
    return has_file_episode(core, s, season_of(s), false);
}
static bool season_has_started(const bs_core *core, const bs_subject *s)
{
    return has_file_episode(core, s, season_of(s), true);
}
static bool series_has_unwatched(const bs_core *core, const bs_subject *s) { return has_file_episode(core, s, -1, false); }
static bool series_has_started(const bs_core *core, const bs_subject *s) { return has_file_episode(core, s, -1, true); }

static bool on_its_series_page_with_unwatched(const bs_core *core, const bs_subject *s)
{
    return !not_on_its_series_page(core, s) && series_has_unwatched(core, s);
}
static bool on_its_series_page_with_started(const bs_core *core, const bs_subject *s)
{
    return !not_on_its_series_page(core, s) && series_has_started(core, s);
}

/* Marks every Episode with a file in the Season (-1 = the whole Series) in
 * one transaction. Watching is Series activity; marking the whole Series
 * unwatched clears it, so the 6-month clause lets the Series go. */
static void mark_many(bs_core *core, const bs_subject *s, int season, bool watched)
{
    sqlite3 *db = bs_core_library_db(core);
    char *series = series_of(s);
    int64_t now = bs_core_wall_ms(core);
    bs_library_episodes eps = {0};
    char *error = NULL;
    bool ok = series && bs_library_series_episodes(db, series, now, &eps) && bs_db_begin(db, &error);
    size_t marked = 0;
    for (size_t i = 0; ok && i < eps.count; i++) {
        const bs_library_episode *e = &eps.items[i];
        if (!e->file_id || (season >= 0 && e->season != season))
            continue;
        ok = bs_state_mark_watched(db, e->key, watched, now, &error);
        marked++;
    }
    if (ok && watched)
        ok = bs_state_touch_series_activity(db, series, now, &error);
    else if (ok && season < 0)
        ok = bs_state_clear_series_activity(db, series, &error);
    if (ok)
        ok = bs_db_commit(db, &error);
    if (!ok) {
        bs_db_rollback(db);
        BS_LOG_E("core", "%s", error ? error : "bulk mark failed");
    } else {
        BS_LOG_I("core", "marked %zu Episode%s of %s %s", marked, marked == 1 ? "" : "s", series,
                 watched ? "watched" : "unwatched");
        bs_core_data_changed(core);
    }
    free(error);
    bs_library_episodes_clear(&eps);
    free(series);
}
static void mark_season_watched(bs_core *core, const bs_subject *s) { mark_many(core, s, season_of(s), true); }
static void mark_season_unwatched(bs_core *core, const bs_subject *s) { mark_many(core, s, season_of(s), false); }
static void mark_series_watched(bs_core *core, const bs_subject *s) { mark_many(core, s, -1, true); }
static void mark_series_unwatched(bs_core *core, const bs_subject *s) { mark_many(core, s, -1, false); }

/* The Series rows serve a Series card or page, and (as the whole Series) a
 * Season tab. */
#define SERIES_OR_SEASON (BS_MENU_ON(BS_SUBJECT_SERIES) | BS_MENU_ON(BS_SUBJECT_SEASON))

/* Refresh catalog (ticket 17): on Home, whatever is focused (a card, or
 * nothing: an empty Home, or the rail beside it). */
static bool on_home(const bs_core *core, const bs_subject *s)
{
    const bs_screen *content = bs_core_content_screen(core);
    return content && content->kind == BS_SCREEN_home;
}
static void refresh_catalog(bs_core *core, const bs_subject *s) { bs_core_refresh_catalog(core); }

/* Later tickets append rows: Seasons and Series for the marks, Follow /
 * Ignore / Back to automatic (16), Refresh catalog, the sort/filter hint. */
static const bs_menu_entry table[] = {
    {"Mark watched", BS_MENU_ON(BS_SUBJECT_MOVIE), is_unwatched, mark_watched},
    {"Mark unwatched", BS_MENU_ON(BS_SUBJECT_MOVIE), is_watched, mark_unwatched},
    {"Play from start", BS_MENU_ON(BS_SUBJECT_MOVIE), has_resume_point, play_from_start},
    {"Dismiss", BS_MENU_ON(BS_SUBJECT_NOTICE), NULL, dismiss_notice},


    {"Mark watched", BS_MENU_ON(BS_SUBJECT_EPISODE), episode_unwatched, mark_episode_watched},
    {"Mark unwatched", BS_MENU_ON(BS_SUBJECT_EPISODE), episode_row_watched, mark_episode_unwatched},
    {"Go to Series", BS_MENU_ON(BS_SUBJECT_EPISODE), not_on_its_series_page, go_to_series},
    {"Mark Season watched", BS_MENU_ON(BS_SUBJECT_SEASON), season_has_unwatched, mark_season_watched},
    {"Mark Season unwatched", BS_MENU_ON(BS_SUBJECT_SEASON), season_has_started, mark_season_unwatched},
    {"Mark Series watched", SERIES_OR_SEASON, series_has_unwatched, mark_series_watched},
    {"Mark Series unwatched", SERIES_OR_SEASON, series_has_started, mark_series_unwatched},
    {"Follow", SERIES_OR_SEASON, can_follow, follow},
    {"Ignore", SERIES_OR_SEASON, can_ignore, ignore},
    {"Back to automatic", SERIES_OR_SEASON, can_automatic, back_to_automatic},
    /* An Episode (Home's cards, the Series page's rows and main button) is
     * its Series' card too: the Follow rows, and over the Series' own page
     * the Series marks. */
    {"Mark Series watched", BS_MENU_ON(BS_SUBJECT_EPISODE), on_its_series_page_with_unwatched, mark_series_watched},
    {"Mark Series unwatched", BS_MENU_ON(BS_SUBJECT_EPISODE), on_its_series_page_with_started, mark_series_unwatched},
    {"Follow", BS_MENU_ON(BS_SUBJECT_EPISODE), can_follow, follow},
    {"Ignore", BS_MENU_ON(BS_SUBJECT_EPISODE), can_ignore, ignore},
    {"Back to automatic", BS_MENU_ON(BS_SUBJECT_EPISODE), can_automatic, back_to_automatic},
    {"Sort and filter (header above the grid)", BS_MENU_ON(BS_SUBJECT_MOVIE) | BS_MENU_ON(BS_SUBJECT_SERIES),
     on_a_grid, go_to_grid_header},
    {"Refresh catalog",
     BS_MENU_ON(BS_SUBJECT_NONE) | BS_MENU_ON(BS_SUBJECT_MOVIE) | BS_MENU_ON(BS_SUBJECT_SERIES) |
         BS_MENU_ON(BS_SUBJECT_EPISODE),
     on_home, refresh_catalog},
};

size_t bs_menu_entries_for(const bs_core *core, const bs_subject *subject, const bs_menu_entry **out, size_t max)
{
    size_t n = 0;
    /* A subject of kind NONE (nothing focused) gets only the rows that
     * cover NONE. */
    if (!subject || (subject->kind != BS_SUBJECT_NONE && !subject->key))
        return 0;
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        const bs_menu_entry *e = &table[i];
        if (!(e->subjects & BS_MENU_ON(subject->kind)) || (e->applies && !e->applies(core, subject)))
            continue;
        if (n < max)
            out[n] = e;
        n++;
    }
    return n;
}
