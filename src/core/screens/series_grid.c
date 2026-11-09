/*
 * The Series grid: every Series in the Library (at least one Episode with a
 * file) as a poster card, A–Z, in rows of BS_POSTER_GRID_COLUMNS, exactly as
 * the Movies grid: directions move focus and never wrap, Left from the
 * first column and Back go to the rail (the core routes them).
 *
 * Select opens the focused Series' page. A poster carries the Watched tick
 * when every regular Episode with a file is Watched.
 *
 * Still to come: sort/filter/letter strip and first/last/page (19).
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
    bs_library_series_list series;
    int focus; /* index into series, -1 when empty */
} grid_state;

static void load(bs_core *core, grid_state *g)
{
    bs_library_series_list_clear(&g->series);
    bs_library_series_az(bs_core_library_db(core), &g->series);
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    grid_state *g = bs_xcalloc(1, sizeof *g);
    load(core, g);
    g->focus = g->series.count ? 0 : -1;
    screen->state = g;
}

static void leave(bs_core *core, bs_screen *screen)
{
    grid_state *g = screen->state;
    bs_library_series_list_clear(&g->series);
    free(g);
    screen->state = NULL;
}

/* Keeps focus on the same Series if it is still there, else on the nearest
 * position. */
static void on_data_changed(bs_core *core, bs_screen *screen)
{
    grid_state *g = screen->state;
    char *focused = g->focus >= 0 ? bs_xstrdup(g->series.items[g->focus].key) : NULL;
    int old = g->focus;
    load(core, g);
    int count = (int)g->series.count;
    g->focus = count == 0 ? -1 : old < 0 ? 0 : old < count ? old : count - 1;
    for (int i = 0; focused && i < count; i++) {
        if (strcmp(g->series.items[i].key, focused) == 0) {
            g->focus = i;
            break;
        }
    }
    free(focused);
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    grid_state *g = screen->state;
    if (g->focus >= 0 && event->action == BS_ACTION_SELECT) {
        bs_core_push_screen(core, BS_SCREEN_series_page,
                            &(bs_series_page_params){.series_key = g->series.items[g->focus].key});
        return true;
    }
    if (g->focus < 0 || !bs_action_is_direction(event->action))
        return false;
    int next = bs_poster_grid_move(g->focus, (int)g->series.count, event->action);
    if (next < 0)
        return false;
    g->focus = next;
    return true;
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const grid_state *g = screen->state;
    int section = bs_model_add_section(model, BS_SECTION_GRID, "Series", BS_POSTER_GRID_COLUMNS);
    /* Wayfinder 18's empty-grid sentence; the Unwatched-filter variant comes with ticket 19. */
    bs_model_section_set_empty_text(model, section, "No Series yet");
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
    model->focus = g->focus >= 0 ? (bs_focus){section, g->focus} : (bs_focus){-1, -1};
}

const bs_screen_ops bs_screen_series_grid = {
    .name = "series_grid",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .build_model = build_model,
};
