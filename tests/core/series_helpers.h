/* Shared driving helpers for the Series tests (test_series_sync.c,
 * test_series_page.c): starting the core over a fake Sonarr, reaching the
 * Series grid and a Series page, finding rows, and reading state.db. */
#ifndef BS_TEST_SERIES_HELPERS_H
#define BS_TEST_SERIES_HELPERS_H

#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "harness.h"

#define NO_ROW (-2)

static inline void press(bs_core *core, bs_action action) { bs_core_on_action(core, &(bs_action_event){.action = action}); }
static inline const bs_screen_model *model(bs_core *core) { return bs_core_model(core); }
static inline bs_screen_kind top_kind(bs_core *core) { return bs_model_top(model(core))->kind; }

/* Serves `series` from the fake Sonarr, starts the core and lets the
 * startup sync run (Radarr answers 404 and keeps an empty catalog). */
static inline bs_core *start_with_series(test_env *env, const fake_series *series, size_t count)
{
    fake_sonarr_serve(&env->http, series, count);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* Stops and starts the core again on the same stores; its startup sync
 * runs against whatever the fake Sonarr serves now. */
static inline bs_core *restart(test_env *env)
{
    test_env_stop(env);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

/* From the root screen: the rail, then Series. */
static inline void open_series_grid(bs_core *core)
{
    if (top_kind(core) == BS_SCREEN_series_grid)
        return;
    /* Guarded, so a screen with no rail (Getting your library…) fails the
     * test instead of hanging it. */
    for (int guard = 0; guard < 64 && !model(core)->rail.focused; guard++)
        press(core, BS_ACTION_LEFT);
    for (int guard = 0; guard < 8 && model(core)->rail.focus_entry < BS_RAIL_SERIES; guard++)
        press(core, BS_ACTION_DOWN);
    press(core, BS_ACTION_SELECT);
}

static inline const bs_model_section *grid(bs_core *core) { return bs_model_find_section(model(core), BS_SECTION_GRID); }

static inline const bs_model_item *grid_item(bs_core *core, const char *key)
{
    const bs_model_section *g = grid(core);
    for (size_t i = 0; g && i < g->item_count; i++)
        if (strcmp(g->items[i].subject.key, key) == 0)
            return &g->items[i];
    return NULL;
}

/* Opens the Series page for `key` from the Series grid. Returns false if
 * the grid doesn't have it. */
static inline bool open_series(bs_core *core, const char *key)
{
    while (bs_model_top(model(core))->kind != BS_SCREEN_series_grid && model(core)->screen_count > 1) {
        press(core, BS_ACTION_BACK);
        test_answer_stop(core); /* playback asks "Stop watching?" (ticket 68) */
    }
    open_series_grid(core);
    const bs_model_section *g = grid(core);
    int index = -1;
    for (size_t i = 0; g && i < g->item_count; i++)
        if (strcmp(g->items[i].subject.key, key) == 0)
            index = (int)i;
    if (index < 0)
        return false;
    /* Walk focus there: rows of BS_POSTER_GRID_COLUMNS. */
    for (int guard = 0; guard < 400 && model(core)->focus.item != index; guard++)
        press(core, model(core)->focus.item / 7 < index / 7   ? BS_ACTION_DOWN
                    : model(core)->focus.item / 7 > index / 7 ? BS_ACTION_UP
                    : model(core)->focus.item < index         ? BS_ACTION_RIGHT
                                                              : BS_ACTION_LEFT);
    press(core, BS_ACTION_SELECT);
    return top_kind(core) == BS_SCREEN_series_page;
}

static inline const bs_model_section *page_buttons(bs_core *core)
{
    return bs_model_find_section(model(core), BS_SECTION_BUTTONS);
}
static inline const bs_model_section *page_tabs(bs_core *core) { return bs_model_find_section(model(core), BS_SECTION_TABS); }
static inline const bs_model_section *page_rows(bs_core *core)
{
    return bs_model_find_section(model(core), BS_SECTION_EPISODE_LIST);
}

/* The main button, or NULL. */
static inline const bs_model_item *main_button(bs_core *core)
{
    const bs_model_section *b = page_buttons(core);
    return b && b->item_count ? &b->items[0] : NULL;
}

static inline const char *main_label(bs_core *core)
{
    const bs_model_item *b = main_button(core);
    return b ? b->lines[0] : NULL;
}

/* The kind of the focused section, or -1. */
static inline int focused_section(bs_core *core)
{
    const bs_screen_model *m = model(core);
    return m->focus.section >= 0 ? (int)m->sections[m->focus.section].kind : -1;
}

static inline const char *focused_line(bs_core *core)
{
    const bs_model_item *item = bs_model_focused(model(core));
    return item ? item->lines[0] : NULL;
}

/* The selected tab's label. */
static inline const char *selected_tab(bs_core *core)
{
    const bs_model_section *t = page_tabs(core);
    for (size_t i = 0; t && i < t->item_count; i++)
        if (t->items[i].selected)
            return t->items[i].lines[0];
    return NULL;
}

/* The labels of a section's items (line 0), joined with " | ". */
static inline char *labels(const bs_model_section *s)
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

/* Selects the tab labelled `tab` (focus ends on the tabs). */
static inline bool select_tab(bs_core *core, const char *tab)
{
    for (int guard = 0; guard < 20 && focused_section(core) != BS_SECTION_TABS; guard++)
        press(core, focused_section(core) == BS_SECTION_BUTTONS ? BS_ACTION_DOWN : BS_ACTION_UP);
    for (int guard = 0; guard < 20; guard++)
        press(core, BS_ACTION_LEFT);
    for (int guard = 0; guard < 20; guard++) {
        if (selected_tab(core) && strcmp(selected_tab(core), tab) == 0)
            return true;
        press(core, BS_ACTION_RIGHT);
    }
    return false;
}

/* The row labelled `code` ("S1·E2") in the selected Season, or NULL. */
static inline const bs_model_item *row(bs_core *core, const char *code)
{
    const bs_model_section *r = page_rows(core);
    for (size_t i = 0; r && i < r->item_count; i++)
        if (r->items[i].lines[0] && strcmp(r->items[i].lines[0], code) == 0)
            return &r->items[i];
    return NULL;
}

/* Moves focus to the row `code` of Season tab `tab`. */
static inline bool focus_row(bs_core *core, const char *tab, const char *code)
{
    if (!select_tab(core, tab))
        return false;
    press(core, BS_ACTION_DOWN);
    for (int guard = 0; guard < 100; guard++) {
        const char *line = focused_line(core);
        if (line && strcmp(line, code) == 0)
            return true;
        press(core, BS_ACTION_DOWN);
    }
    return false;
}

/* The Menu on the focused item, then its entry `label`. */
static inline bool menu_choose(bs_core *core, const char *label)
{
    press(core, BS_ACTION_MENU);
    const bs_model_section *entries = bs_model_overlay_find_section(model(core), BS_SECTION_BUTTONS);
    if (!entries)
        return false;
    for (size_t i = 0; i < entries->item_count; i++) {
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

/* Marks the row `code` of `tab` watched through the Menu. */
static inline bool mark_row(bs_core *core, const char *tab, const char *code)
{
    return focus_row(core, tab, code) && menu_choose(core, "Mark watched");
}

/* ---- state.db ------------------------------------------------------------------- */

static inline sqlite3 *open_db(char *path, int flags)
{
    sqlite3 *db = NULL;
    sqlite3_open_v2(path, &db, flags, NULL);
    free(path);
    return db;
}

static inline int64_t state_int(test_env *env, const char *sql, const char *key)
{
    sqlite3 *db = open_db(bs_dirs_state_db(&env->dirs), SQLITE_OPEN_READONLY);
    int64_t out = NO_ROW;
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW)
            out = sqlite3_column_type(st, 0) == SQLITE_NULL ? -1 : sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return out;
}

static inline int64_t watched_of(test_env *env, const char *key)
{
    return state_int(env, "SELECT watched FROM watch_state WHERE key = ?1", key);
}

static inline int64_t episode_arrival_of(test_env *env, const char *key)
{
    return state_int(env, "SELECT arrival_ms FROM episode_arrival WHERE key = ?1", key);
}

/* Stops the core, runs `sql` (with ?1 = key) on state.db and starts it again. */
static inline bs_core *restart_with_state(test_env *env, const char *sql, const char *key)
{
    test_env_stop(env);
    sqlite3 *db = open_db(bs_dirs_state_db(&env->dirs), SQLITE_OPEN_READWRITE);
    sqlite3_stmt *st;
    CHECK(sqlite3_prepare_v2(db, sql, -1, &st, NULL) == SQLITE_OK);
    sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
    CHECK(sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    sqlite3_close(db);
    return test_env_start(env);
}

#endif
