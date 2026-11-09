/*
 * Home, Series and Search until their tickets land: each draws just its
 * heading where the grid's heading goes. Their tickets replace these
 * painters (and the matching core files) wholesale.
 */
#include <stdlib.h>

#include "ui/grid_layout.h"
#include "ui/screens/painter.h"

static void *create(void) { return calloc(1, 1); }
static void destroy(void *state) { free(state); }
static void update(void *state, const bs_screen_model *m, double now, bool entered) {}
static double animations_end(const void *state, double now) { return -1; }

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    bs_grid_layout L = bs_grid_layout_posters(7);
    const char *title = m->section_count && m->sections[0].title ? m->sections[0].title : "";
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 64, L.title_x, L.title_baseline, title, BS_COLOR_TEXT);
}

#define PLACEHOLDER_PAINTER(id)                                                            \
    const bs_painter bs_painter_##id = {                                                   \
        .name = #id,                                                                       \
        .create = create,                                                                  \
        .destroy = destroy,                                                                \
        .update = update,                                                                  \
        .draw = draw,                                                                      \
        .animations_end = animations_end,                                                  \
    };

PLACEHOLDER_PAINTER(home)
PLACEHOLDER_PAINTER(series_grid)
PLACEHOLDER_PAINTER(search)
