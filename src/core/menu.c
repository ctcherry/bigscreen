#include "core/menu.h"

#include <stdlib.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/screens/poster_grid.h"
#include "core/screens/series_page.h"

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
    {"Sort and filter (header above the grid)", BS_MENU_ON(BS_SUBJECT_MOVIE) | BS_MENU_ON(BS_SUBJECT_SERIES),
     on_a_grid, go_to_grid_header},
};

size_t bs_menu_entries_for(const bs_core *core, const bs_subject *subject, const bs_menu_entry **out, size_t max)
{
    size_t n = 0;
    if (!subject || subject->kind == BS_SUBJECT_NONE || !subject->key)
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
