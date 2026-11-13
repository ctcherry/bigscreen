#include "core/screens/poster_grid.h"

#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/log.h"
#include "core/screens/screen.h"
#include "core/screens/series_page.h"
#include "core/screens/title_model.h"
#include "core/tunables.h"
#include "core/util.h"

int bs_poster_grid_move(int focus, int count, int cols, bs_action action)
{
    int col = focus % cols;
    switch (action) {
    case BS_ACTION_LEFT:
        return col > 0 ? focus - 1 : -1;
    case BS_ACTION_RIGHT:
        return col < cols - 1 && focus + 1 < count ? focus + 1 : -1;
    case BS_ACTION_UP:
        return focus >= cols ? focus - cols : -1;
    case BS_ACTION_DOWN:
        if (focus + cols < count)
            return focus + cols;
        /* The last row is short: go to its last poster. */
        return focus / cols < (count - 1) / cols ? count - 1 : -1;
    default:
        return -1;
    }
}

/* ---- Letters ------------------------------------------------------------------ */

int bs_letter_slot(char letter) { return letter >= 'A' && letter <= 'Z' ? letter - 'A' + 1 : 0; }

char bs_letter_of_slot(int slot) { return slot >= 1 && slot < BS_LETTER_SLOTS ? (char)('A' + slot - 1) : '#'; }

/* The first item filed under `slot`, or -1. */
static int first_in_slot(const char *letters, int count, int slot)
{
    for (int i = 0; i < count; i++)
        if (bs_letter_slot(letters[i]) == slot)
            return i;
    return -1;
}

int bs_letter_jump_index(const char *letters, int count, int slot)
{
    if (count <= 0)
        return -1;
    if (slot < 0)
        slot = 0;
    for (int s = slot; s < BS_LETTER_SLOTS; s++) {
        int at = first_in_slot(letters, count, s);
        if (at >= 0)
            return at;
    }
    for (int s = slot - 1; s >= 0; s--) {
        int at = first_in_slot(letters, count, s);
        if (at >= 0)
            return at;
    }
    return count - 1;
}

/* ---- State ---------------------------------------------------------------------- */

void bs_poster_grid_init(bs_core *core, bs_poster_grid *pg, const char *pref_name)
{
    *pg = (bs_poster_grid){.pref_name = pref_name, .focus = -1};
    pg->prefs = bs_library_grid_prefs(bs_core_library_db(core), pref_name);
}

void bs_poster_grid_free(bs_poster_grid *pg)
{
    free(pg->letters);
    pg->letters = NULL;
}

bool bs_poster_grid_header_visible(const bs_poster_grid *pg) { return pg->count > 0 || pg->prefs.unwatched_only; }

bool bs_poster_grid_strip_visible(const bs_poster_grid *pg) { return pg->count > 0 && pg->prefs.sort == BS_SORT_AZ; }

void bs_poster_grid_set_items(bs_poster_grid *pg, const char *letters, int count, int focus)
{
    free(pg->letters);
    pg->letters = count > 0 ? bs_xmalloc((size_t)count) : NULL;
    if (count > 0)
        memcpy(pg->letters, letters, (size_t)count);
    pg->count = count;
    pg->focus = count == 0 ? -1 : focus < 0 ? 0 : focus >= count ? count - 1 : focus;
    if (pg->count == 0 && bs_poster_grid_header_visible(pg)) {
        /* Focus goes to the header, and where it already was stays (Sort
         * after a sort; CS-13). */
        if (pg->zone != BS_GRID_ZONE_HEADER) {
            pg->zone = BS_GRID_ZONE_HEADER;
            pg->header_focus = BS_GRID_HEADER_UNWATCHED;
        }
    } else if (pg->count == 0 || (pg->zone == BS_GRID_ZONE_STRIP && !bs_poster_grid_strip_visible(pg))) {
        pg->zone = BS_GRID_ZONE_GRID;
    }
}

/* ---- Actions ---------------------------------------------------------------------- */

static void save_prefs(bs_core *core, const bs_poster_grid *pg)
{
    bs_core_save_grid_prefs(core, pg->pref_name, pg->prefs);
}

int bs_poster_grid_page(int focus, int count, int cols, bs_action action)
{
    if (focus < 0 || count <= 0 || cols <= 0)
        return -1;
    int rows = BS_GRID_PAGE_ROWS;
    int next;
    if (action == BS_ACTION_PAGE_UP) {
        next = focus - rows * cols;
        while (next < 0)
            next += cols; /* the top row, same column */
    } else if (action == BS_ACTION_PAGE_DOWN) {
        next = focus + rows * cols;
        int last_row = (count - 1) / cols;
        if (next / cols > last_row)
            next = last_row * cols + focus % cols;
        if (next >= count)
            next = count - 1;
    } else {
        return -1;
    }
    return next == focus ? -1 : next;
}

static bs_grid_result on_grid(bs_poster_grid *pg, bs_action action)
{
    if (pg->focus < 0)
        return BS_GRID_IGNORED;
    if (action == BS_ACTION_PAGE_UP || action == BS_ACTION_PAGE_DOWN) {
        int next = bs_poster_grid_page(pg->focus, pg->count, BS_POSTER_GRID_COLUMNS, action);
        if (next < 0)
            return BS_GRID_IGNORED; /* at the edge: nothing changes */
        pg->focus = next;
        return BS_GRID_HANDLED;
    }
    if (bs_action_is_direction(action)) {
        int next = bs_poster_grid_move(pg->focus, pg->count, BS_POSTER_GRID_COLUMNS, action);
        if (next >= 0) {
            pg->focus = next;
            return BS_GRID_HANDLED;
        }
        if (action == BS_ACTION_UP && bs_poster_grid_header_visible(pg)) {
            pg->zone = BS_GRID_ZONE_HEADER;
            return BS_GRID_HANDLED;
        }
        if (action == BS_ACTION_RIGHT && bs_poster_grid_strip_visible(pg)) {
            pg->zone = BS_GRID_ZONE_STRIP;
            pg->strip_focus = bs_letter_slot(pg->letters[pg->focus]);
            return BS_GRID_HANDLED;
        }
    }
    return BS_GRID_IGNORED;
}

static bs_grid_result on_header(bs_core *core, bs_poster_grid *pg, bs_action action)
{
    switch (action) {
    case BS_ACTION_LEFT:
        if (pg->header_focus == 0)
            return BS_GRID_IGNORED; /* the rail */
        pg->header_focus--;
        return BS_GRID_HANDLED;
    case BS_ACTION_RIGHT:
        if (pg->header_focus < BS_GRID_HEADER_ITEMS - 1)
            pg->header_focus++;
        return BS_GRID_HANDLED;
    case BS_ACTION_DOWN:
        if (pg->count > 0)
            pg->zone = BS_GRID_ZONE_GRID;
        return BS_GRID_HANDLED;
    case BS_ACTION_UP:
        return BS_GRID_HANDLED;
    case BS_ACTION_SELECT:
        if (pg->header_focus == BS_GRID_HEADER_SORT)
            pg->prefs.sort = (bs_grid_sort)((pg->prefs.sort + 1) % BS_SORT_COUNT);
        else
            pg->prefs.unwatched_only = !pg->prefs.unwatched_only;
        save_prefs(core, pg);
        return BS_GRID_PREFS_CHANGED;
    default:
        return BS_GRID_IGNORED;
    }
}

static bs_grid_result on_strip(bs_poster_grid *pg, bs_action action)
{
    switch (action) {
    case BS_ACTION_UP:
        if (pg->strip_focus > 0)
            pg->strip_focus--;
        return BS_GRID_HANDLED;
    case BS_ACTION_DOWN:
        if (pg->strip_focus < BS_LETTER_SLOTS - 1)
            pg->strip_focus++;
        return BS_GRID_HANDLED;
    case BS_ACTION_RIGHT:
        return BS_GRID_HANDLED; /* the edge of the screen */
    case BS_ACTION_LEFT:
    case BS_ACTION_BACK:
        pg->zone = BS_GRID_ZONE_GRID;
        return BS_GRID_HANDLED;
    case BS_ACTION_SELECT: {
        int at = bs_letter_jump_index(pg->letters, pg->count, pg->strip_focus);
        if (at >= 0)
            pg->focus = at;
        pg->zone = BS_GRID_ZONE_GRID;
        return BS_GRID_HANDLED;
    }
    default:
        return BS_GRID_IGNORED;
    }
}

bs_grid_result bs_poster_grid_on_action(bs_core *core, bs_poster_grid *pg, bs_action action)
{
    /* Menu on an empty, filtered grid: the hint says it turns the filter off. */
    if (action == BS_ACTION_MENU) {
        if (pg->count > 0 || !pg->prefs.unwatched_only)
            return BS_GRID_IGNORED;
        pg->prefs.unwatched_only = false;
        save_prefs(core, pg);
        return BS_GRID_PREFS_CHANGED;
    }
    /* first / last: the first or last poster from any zone (CS-4). */
    int end = bs_action_list_end(action, pg->count);
    if (action == BS_ACTION_FIRST || action == BS_ACTION_LAST) {
        if (end < 0 || (pg->zone == BS_GRID_ZONE_GRID && pg->focus == end))
            return BS_GRID_IGNORED;
        pg->zone = BS_GRID_ZONE_GRID;
        pg->focus = end;
        return BS_GRID_HANDLED;
    }
    switch (pg->zone) {
    case BS_GRID_ZONE_HEADER:
        return on_header(core, pg, action);
    case BS_GRID_ZONE_STRIP:
        return on_strip(pg, action);
    case BS_GRID_ZONE_GRID:
    default:
        return on_grid(pg, action);
    }
}

/* ---- Reaching a grid from outside ------------------------------------------------------ */

static bs_poster_grid *grid_of_screen(const struct bs_screen *screen)
{
    if (!screen || (screen->kind != BS_SCREEN_movies_grid && screen->kind != BS_SCREEN_series_grid))
        return NULL;
    return screen->state;
}

bool bs_poster_grid_letter_step(struct bs_screen *screen, int step)
{
    bs_poster_grid *pg = grid_of_screen(screen);
    if (!pg || !bs_poster_grid_strip_visible(pg) || pg->focus < 0 || step == 0)
        return false;
    int dir = step < 0 ? -1 : 1;
    for (int s = bs_letter_slot(pg->letters[pg->focus]) + dir; s >= 0 && s < BS_LETTER_SLOTS; s += dir) {
        int at = first_in_slot(pg->letters, pg->count, s);
        if (at >= 0) {
            pg->focus = at;
            pg->zone = BS_GRID_ZONE_GRID;
            return true;
        }
    }
    return false;
}

bool bs_poster_grid_focus(bs_poster_grid *pg, bs_section_kind kind, int item)
{
    switch (kind) {
    case BS_SECTION_BUTTONS:
        if (!bs_poster_grid_header_visible(pg) || item < 0 || item >= BS_GRID_HEADER_ITEMS)
            return false;
        pg->zone = BS_GRID_ZONE_HEADER;
        pg->header_focus = item;
        return true;
    case BS_SECTION_GRID:
        if (item < 0 || item >= pg->count)
            return false;
        pg->zone = BS_GRID_ZONE_GRID;
        pg->focus = item;
        return true;
    case BS_SECTION_LETTER_STRIP:
        if (!bs_poster_grid_strip_visible(pg) || item < 0 || item >= BS_LETTER_SLOTS)
            return false;
        pg->zone = BS_GRID_ZONE_STRIP;
        pg->strip_focus = item;
        return true;
    default:
        return false;
    }
}

bool bs_poster_grid_content_is_grid(const bs_core *core) { return grid_of_screen(bs_core_content_screen(core)) != NULL; }

void bs_poster_grid_focus_header(bs_core *core)
{
    bs_poster_grid *pg = grid_of_screen(bs_core_content_screen(core));
    if (pg && bs_poster_grid_header_visible(pg)) {
        pg->zone = BS_GRID_ZONE_HEADER;
        pg->header_focus = BS_GRID_HEADER_SORT;
        bs_core_model_changed(core); /* rebuilds the model; no data changed (X-5) */
    }
}

/* ---- Screen Model ------------------------------------------------------------------------ */

int bs_poster_grid_model_header(bs_screen_model *model, const bs_poster_grid *pg)
{
    if (!bs_poster_grid_header_visible(pg))
        return -1;
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    bs_model_item *sort = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
    bs_model_item_set_line(sort, 0, "Sort");
    bs_model_item_set_line(sort, 1, "%s", bs_grid_sort_label(pg->prefs.sort));
    bs_model_item *filter = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
    bs_model_item_set_line(filter, 0, "Unwatched only");
    bs_model_item_set_line(filter, 1, "%s", pg->prefs.unwatched_only ? "On" : "Off");
    filter->selected = pg->prefs.unwatched_only;
    return section;
}

int bs_poster_grid_model_strip(bs_screen_model *model, const bs_poster_grid *pg)
{
    if (!bs_poster_grid_strip_visible(pg))
        return -1;
    bool present[BS_LETTER_SLOTS] = {false};
    for (int i = 0; i < pg->count; i++)
        present[bs_letter_slot(pg->letters[i])] = true;
    int current = pg->focus >= 0 ? bs_letter_slot(pg->letters[pg->focus]) : -1;
    int section = bs_model_add_section(model, BS_SECTION_LETTER_STRIP, NULL, 0);
    for (int s = 0; s < BS_LETTER_SLOTS; s++) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%c", bs_letter_of_slot(s));
        item->disabled = !present[s];
        item->selected = s == current;
    }
    return section;
}

void bs_poster_grid_model_empty(bs_screen_model *model, int grid_section, const bs_poster_grid *pg, const char *noun,
                                const char *plain)
{
    if (pg->prefs.unwatched_only) {
        char *text = bs_xasprintf("You've watched every %s here", noun);
        bs_model_section_set_empty_text(model, grid_section, text);
        free(text);
        bs_model_section_set_empty_hint(model, grid_section, "Press Menu to turn the Unwatched filter off");
    } else {
        bs_model_section_set_empty_text(model, grid_section, plain);
    }
}

void bs_poster_grid_model_focus(bs_screen_model *model, const bs_poster_grid *pg, int header, int grid, int strip)
{
    model->focus = (bs_focus){-1, -1};
    if (pg->zone == BS_GRID_ZONE_HEADER && header >= 0)
        model->focus = (bs_focus){header, pg->header_focus};
    else if (pg->zone == BS_GRID_ZONE_STRIP && strip >= 0)
        model->focus = (bs_focus){strip, pg->strip_focus};
    else if (pg->focus >= 0)
        model->focus = (bs_focus){grid, pg->focus};
}

/* ---- The grid screen ------------------------------------------------------------------- */

/*
 * The Movies grid and the Series grid are one screen, driven by a table
 * (CS-7). Each shows every Title of its kind in the Library (a Series: at
 * least one Episode with a file) as a poster card, in rows of
 * BS_POSTER_GRID_COLUMNS, in the remembered sort and filter. Directions move
 * focus and never wrap; page keys move by a screenful; Left from the first
 * column and Back go to the rail (the core routes them). Select opens the
 * focused Title's page. A Movie's poster carries its Watched tick, Resume
 * Point bar and can't-play mark; a Series' carries the Watched tick when
 * every regular Episode with a file is Watched. First/last are not
 * implemented yet (CS-4).
 */

typedef struct grid_state grid_state;

typedef struct grid_def {
    const char *pref_name; /* "movies" / "series": the grid_prefs row */
    const char *title;     /* "Movies" / "Series": the section's title */
    const char *noun;      /* "Movie" / "Series", for the filtered-empty sentence */
    const char *empty;     /* "No Movies yet" / "No Series yet" */
    void (*query)(sqlite3 *db, bs_grid_prefs prefs, grid_state *g); /* replaces g's list */
    int (*count)(const grid_state *g);
    const char *(*key_at)(const grid_state *g, int i);
    char (*letter_at)(const grid_state *g, int i);
    /* Adds poster i to `section` with what only this kind knows (tick, bar, the can't-play mark). */
    void (*add_item)(const bs_core *core, const grid_state *g, int i, bs_screen_model *model, int section);
    void (*open)(bs_core *core, const char *key);
} grid_def;

struct grid_state {
    bs_poster_grid pg; /* first: bs_poster_grid_letter_step reaches it through the screen */
    const grid_def *def;
    bs_library_movies movies;      /* the Movies grid's list */
    bs_library_series_list series; /* the Series grid's */
};

/* -- Movies -- */

static void movies_query(sqlite3 *db, bs_grid_prefs prefs, grid_state *g)
{
    bs_library_movies_clear(&g->movies);
    bs_library_movies_query(db, prefs, &g->movies);
}

static int movies_count(const grid_state *g) { return (int)g->movies.count; }
static const char *movie_key_at(const grid_state *g, int i) { return g->movies.items[i].key; }
static char movie_letter_at(const grid_state *g, int i) { return g->movies.items[i].letter; }

static void movie_add_item(const bs_core *core, const grid_state *g, int i, bs_screen_model *model, int section)
{
    const bs_library_movie *m = &g->movies.items[i];
    bs_title_facts facts = bs_title_facts_of_movie(m, NULL);
    bs_model_item *item = bs_title_poster_item(model, section, &facts);
    item->watched = m->watch.watched;
    item->progress = bs_watch_progress(&m->watch, m->runtime_min);
    item->unplayable = bs_library_unplayable(bs_core_library_db(core), BS_SUBJECT_MOVIE, m->key, NULL); /* 21 */
}

static void open_movie(bs_core *core, const char *key) { bs_core_push_screen(core, BS_SCREEN_movie_page, key); }

/* -- Series -- */

static void series_query(sqlite3 *db, bs_grid_prefs prefs, grid_state *g)
{
    bs_library_series_list_clear(&g->series);
    bs_library_series_query(db, prefs, &g->series);
}

static int series_count(const grid_state *g) { return (int)g->series.count; }
static const char *series_key_at(const grid_state *g, int i) { return g->series.items[i].key; }
static char series_letter_at(const grid_state *g, int i) { return g->series.items[i].letter; }

static void series_add_item(const bs_core *core, const grid_state *g, int i, bs_screen_model *model, int section)
{
    (void)core;
    const bs_library_series *s = &g->series.items[i];
    bs_title_facts facts = bs_title_facts_of_series(s, NULL);
    bs_model_item *item = bs_title_poster_item(model, section, &facts);
    item->watched = s->watched;
}

static void open_series(bs_core *core, const char *key)
{
    bs_core_push_screen(core, BS_SCREEN_series_page, &(bs_series_page_params){.series_key = key});
}

static const grid_def movies_def = {
    .pref_name = "movies",
    .title = "Movies",
    .noun = "Movie",
    .empty = "No Movies yet",
    .query = movies_query,
    .count = movies_count,
    .key_at = movie_key_at,
    .letter_at = movie_letter_at,
    .add_item = movie_add_item,
    .open = open_movie,
};

static const grid_def series_def = {
    .pref_name = "series",
    .title = "Series",
    .noun = "Series",
    .empty = "No Series yet",
    .query = series_query,
    .count = series_count,
    .key_at = series_key_at,
    .letter_at = series_letter_at,
    .add_item = series_add_item,
    .open = open_series,
};

/* -- The screen, written once -- */

/* Loads the Titles as the remembered sort and filter list them. Focus goes
 * to `keep` (a key) if it is still listed, else stays on the nearest index. */
static void load(bs_core *core, grid_state *g, const char *keep)
{
    int old = g->pg.focus;
    g->def->query(bs_core_library_db(core), g->pg.prefs, g);
    int count = g->def->count(g);
    char *letters = count ? bs_xmalloc((size_t)count) : NULL;
    int focus = old;
    for (int i = 0; i < count; i++) {
        letters[i] = g->def->letter_at(g, i);
        if (keep && strcmp(g->def->key_at(g, i), keep) == 0)
            focus = i;
    }
    bs_poster_grid_set_items(&g->pg, letters, count, focus);
    free(letters);
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    (void)params;
    grid_state *g = bs_xcalloc(1, sizeof *g);
    g->def = screen->kind == BS_SCREEN_series_grid ? &series_def : &movies_def;
    bs_poster_grid_init(core, &g->pg, g->def->pref_name);
    load(core, g, NULL);
    screen->state = g;
}

static void leave(bs_core *core, bs_screen *screen)
{
    (void)core;
    grid_state *g = screen->state;
    bs_library_movies_clear(&g->movies);
    bs_library_series_list_clear(&g->series);
    bs_poster_grid_free(&g->pg);
    free(g);
    screen->state = NULL;
}

static char *focused_key(const grid_state *g)
{
    return g->pg.focus >= 0 ? bs_xstrdup(g->def->key_at(g, g->pg.focus)) : NULL;
}

/* Keeps focus on the same Title if it is still there, else on the nearest
 * position. */
static void on_data_changed(bs_core *core, bs_screen *screen)
{
    grid_state *g = screen->state;
    char *keep = focused_key(g);
    load(core, g, keep);
    free(keep);
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    grid_state *g = screen->state;
    if (g->pg.zone == BS_GRID_ZONE_GRID && g->pg.focus >= 0 && event->action == BS_ACTION_SELECT) {
        g->def->open(core, g->def->key_at(g, g->pg.focus));
        return true;
    }
    char *keep = focused_key(g);
    bs_grid_result result = bs_poster_grid_on_action(core, &g->pg, event->action);
    if (result == BS_GRID_PREFS_CHANGED)
        load(core, g, keep); /* the same Title stays focused if it is still listed */
    free(keep);
    return result != BS_GRID_IGNORED;
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const grid_state *g = screen->state;
    int header = bs_poster_grid_model_header(model, &g->pg);
    int section = bs_model_add_section(model, BS_SECTION_GRID, g->def->title, BS_POSTER_GRID_COLUMNS);
    /* Wayfinder 18's empty-grid sentences. */
    bs_poster_grid_model_empty(model, section, &g->pg, g->def->noun, g->def->empty);
    int count = g->def->count(g);
    for (int i = 0; i < count; i++)
        g->def->add_item(core, g, i, model, section);
    int strip = bs_poster_grid_model_strip(model, &g->pg);
    bs_poster_grid_model_focus(model, &g->pg, header, section, strip);
}

/* The mouse (ticket 23): the header, a poster or a letter. */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    return bs_poster_grid_focus(screen->state, kind, item); /* the grid is the state's first member */
}

const bs_screen_ops bs_screen_movies_grid = {
    .name = "movies_grid",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .reloads_on = BS_CHANGE_WATCH | BS_CHANGE_TITLES,
    .build_model = build_model,
    .on_focus = on_focus,
};

const bs_screen_ops bs_screen_series_grid = {
    .name = "series_grid",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .reloads_on = BS_CHANGE_WATCH | BS_CHANGE_TITLES,
    .build_model = build_model,
    .on_focus = on_focus,
};
