/*
 * The Movies grid: every Movie in the Library as a poster card, A–Z, in
 * rows of BS_POSTER_GRID_COLUMNS. Directions move focus and never wrap.
 *
 * Select opens the focused Movie's page; Left from the first column and
 * Back go to the rail (the core routes them). Each poster carries its
 * Watched tick and Resume Point bar.
 *
 * Still to come: sort/filter/letter strip and first/last/page (19).
 */
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/screens/screen.h"
#include "core/tunables.h"
#include "core/util.h"

typedef struct grid_state {
    bs_library_movies movies;
    int focus; /* index into movies, -1 when empty */
} grid_state;

static void load(bs_core *core, grid_state *g)
{
    bs_library_movies_clear(&g->movies);
    bs_library_movies_az(bs_core_library_db(core), &g->movies);
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    grid_state *g = bs_xcalloc(1, sizeof *g);
    load(core, g);
    g->focus = g->movies.count ? 0 : -1;
    screen->state = g;
}

static void leave(bs_core *core, bs_screen *screen)
{
    grid_state *g = screen->state;
    bs_library_movies_clear(&g->movies);
    free(g);
    screen->state = NULL;
}

/* Keeps focus on the same Movie if it is still there, else on the nearest
 * position. */
static void on_data_changed(bs_core *core, bs_screen *screen)
{
    grid_state *g = screen->state;
    char *focused = g->focus >= 0 ? bs_xstrdup(g->movies.items[g->focus].key) : NULL;
    int old = g->focus;
    load(core, g);
    int count = (int)g->movies.count;
    g->focus = count == 0 ? -1 : old < 0 ? 0 : old < count ? old : count - 1;
    for (int i = 0; focused && i < count; i++) {
        if (strcmp(g->movies.items[i].key, focused) == 0) {
            g->focus = i;
            break;
        }
    }
    free(focused);
}

/* The index focus moves to, or -1 at an edge. */
static int move(int focus, int count, bs_action action)
{
    const int cols = BS_POSTER_GRID_COLUMNS;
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

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    grid_state *g = screen->state;
    if (g->focus >= 0 && event->action == BS_ACTION_SELECT) {
        bs_core_push_screen(core, BS_SCREEN_movie_page, g->movies.items[g->focus].key);
        return true;
    }
    if (g->focus < 0 || !bs_action_is_direction(event->action))
        return false;
    int next = move(g->focus, (int)g->movies.count, event->action);
    if (next < 0)
        return false;
    g->focus = next;
    return true;
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const grid_state *g = screen->state;
    int section = bs_model_add_section(model, BS_SECTION_GRID, "Movies", BS_POSTER_GRID_COLUMNS);
    /* Wayfinder 18's empty-grid sentence; the Unwatched-filter variant comes with ticket 19. */
    bs_model_section_set_empty_text(model, section, "No Movies yet");
    for (size_t i = 0; i < g->movies.count; i++) {
        const bs_library_movie *m = &g->movies.items[i];
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_POSTER, BS_SUBJECT_MOVIE, m->key);
        bs_model_item_set_line(item, 0, "%s", m->title);
        if (m->year > 0)
            bs_model_item_set_line(item, 1, "%d", m->year);
        bs_model_item_set_image(item, BS_IMAGE_POSTER, m->poster);
        bs_model_item_set_image(item, BS_IMAGE_FANART, m->fanart);
        bs_model_item_set_image(item, BS_IMAGE_CLEARLOGO, m->clearlogo);
        item->watched = m->watch.watched;
        item->progress = bs_watch_progress(&m->watch, m->runtime_min);
    }
    model->focus = g->focus >= 0 ? (bs_focus){section, g->focus} : (bs_focus){-1, -1};
}

const bs_screen_ops bs_screen_movies_grid = {
    .name = "movies_grid",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .build_model = build_model,
};
