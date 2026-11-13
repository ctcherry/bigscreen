/*
 * The Series grid: every Series in the Library (at least one Episode with a
 * file) as a poster card, A–Z, in rows of BS_POSTER_GRID_COLUMNS, exactly as
 * the Movies grid: directions move focus and never wrap, Left from the
 * first column and Back go to the rail (the core routes them).
 *
 * Select opens the focused Series' page. A poster carries the Watched tick
 * when every regular Episode with a file is Watched.
 *
 * Above the grid: the Sort and Unwatched-only header (Up from the top row);
 * beside it, for A–Z, the letter strip (Right from the last column). Both,
 * and their prefs, live in core/screens/poster_grid.c. Page keys move by a screenful;
 * first/last are not implemented yet (CS-4).
 */
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/screens/poster_grid.h"
#include "core/screens/screen.h"
#include "core/screens/series_page.h"
#include "core/tunables.h"
#include "core/util.h"

typedef struct grid_state {
    bs_poster_grid pg; /* first: bs_poster_grid_letter_step reaches it through the screen */
    bs_library_series_list series;
} grid_state;

/* Loads the Seriess as the remembered sort and filter list them. Focus goes
 * to `keep` (a key) if it is still listed, else stays on the nearest index. */
static void load(bs_core *core, grid_state *g, const char *keep)
{
    int old = g->pg.focus;
    bs_library_series_list_clear(&g->series);
    bs_library_series_query(bs_core_library_db(core), g->pg.prefs, &g->series);
    int count = (int)g->series.count;
    char *letters = count ? bs_xmalloc((size_t)count) : NULL;
    int focus = old;
    for (int i = 0; i < count; i++) {
        letters[i] = g->series.items[i].letter;
        if (keep && strcmp(g->series.items[i].key, keep) == 0)
            focus = i;
    }
    bs_poster_grid_set_items(&g->pg, letters, count, focus);
    free(letters);
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    grid_state *g = bs_xcalloc(1, sizeof *g);
    bs_poster_grid_init(core, &g->pg, "series");
    load(core, g, NULL);
    screen->state = g;
}

static void leave(bs_core *core, bs_screen *screen)
{
    grid_state *g = screen->state;
    bs_library_series_list_clear(&g->series);
    bs_poster_grid_free(&g->pg);
    free(g);
    screen->state = NULL;
}

static char *focused_key(const grid_state *g)
{
    return g->pg.focus >= 0 ? bs_xstrdup(g->series.items[g->pg.focus].key) : NULL;
}

/* Keeps focus on the same Series if it is still there, else on the nearest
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
        bs_core_push_screen(core, BS_SCREEN_series_page,
                            &(bs_series_page_params){.series_key = g->series.items[g->pg.focus].key});
        return true;
    }
    char *keep = focused_key(g);
    bs_grid_result result = bs_poster_grid_on_action(core, &g->pg, event->action);
    if (result == BS_GRID_PREFS_CHANGED)
        load(core, g, keep); /* the same Series stays focused if it is still listed */
    free(keep);
    return result != BS_GRID_IGNORED;
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const grid_state *g = screen->state;
    int header = bs_poster_grid_model_header(model, &g->pg);
    int section = bs_model_add_section(model, BS_SECTION_GRID, "Series", BS_POSTER_GRID_COLUMNS);
    /* Wayfinder 18's empty-grid sentences. */
    bs_poster_grid_model_empty(model, section, &g->pg, "Series", "No Series yet");
    for (size_t i = 0; i < g->series.count; i++) {
        const bs_library_series *s = &g->series.items[i];
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_POSTER, BS_SUBJECT_SERIES, s->key);
        bs_model_item_set_line(item, 0, "%s", s->title);
        if (s->year > 0)
            bs_model_item_set_line(item, 1, "%d", s->year);
        bs_model_item_set_image(item, BS_IMAGE_POSTER, s->poster);
        bs_model_item_set_image(item, BS_IMAGE_FANART, s->fanart);
        bs_model_item_set_image(item, BS_IMAGE_CLEARLOGO, s->clearlogo);
        item->watched = s->watched;
    }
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
