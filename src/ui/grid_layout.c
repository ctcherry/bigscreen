#include "ui/grid_layout.h"

#include <math.h>

bs_view bs_view_fit(int fb_w, int fb_h)
{
    if (fb_w <= 0 || fb_h <= 0)
        return (bs_view){.scale = 1};
    float sx = (float)fb_w / BS_CANVAS_W, sy = (float)fb_h / BS_CANVAS_H;
    float s = sx < sy ? sx : sy;
    return (bs_view){
        .scale = s,
        .off_x = ((float)fb_w - BS_CANVAS_W * s) / 2,
        .off_y = ((float)fb_h - BS_CANVAS_H * s) / 2,
    };
}

/* Visual reference A-movies-grid: heading top-left, seven 2:3 posters a
 * row, the third row cut by the bottom of the screen. The left edge leaves
 * room for the rail (ticket 07) and the right edge for the letter strip
 * (ticket 19), both inside the safe margins. */
#define GRID_LEFT 168.0f
#define GRID_RIGHT (BS_CANVAS_W - BS_SAFE_X - 48.0f)
#define GRID_TOP 184.0f

static bs_grid_layout posters(int columns, float right)
{
    if (columns < 1)
        columns = 1;
    bs_grid_layout g = {
        .columns = columns,
        .left = GRID_LEFT,
        .top = GRID_TOP,
        .gap_x = 20.0f,
        .gap_y = 28.0f,
        .view_bottom = BS_CANVAS_H - BS_SAFE_Y,
        .title_x = GRID_LEFT,
        .title_baseline = 136.0f,
    };
    g.card_w = (right - GRID_LEFT - g.gap_x * (float)(columns - 1)) / (float)columns;
    g.card_h = g.card_w * 1.5f;
    return g;
}

bs_grid_layout bs_grid_layout_posters(int columns) { return posters(columns, GRID_RIGHT); }

bs_grid_layout bs_grid_layout_posters_with_strip(int columns)
{
    return posters(columns, BS_CANVAS_W - BS_SAFE_X - BS_GRID_STRIP_W - 24.0f);
}

float bs_grid_row_pitch(const bs_grid_layout *g) { return g->card_h + g->gap_y; }

bs_rect bs_grid_cell(const bs_grid_layout *g, int index)
{
    int row = index / g->columns, col = index % g->columns;
    return (bs_rect){
        .x = g->left + (float)col * (g->card_w + g->gap_x),
        .y = g->top + (float)row * bs_grid_row_pitch(g),
        .w = g->card_w,
        .h = g->card_h,
    };
}

float bs_grid_scroll_for_focus(const bs_grid_layout *g, int focus, int count)
{
    if (focus < 0 || count <= 0)
        return 0;
    int rows = (count + g->columns - 1) / g->columns;
    int row = focus / g->columns;
    float pitch = bs_grid_row_pitch(g);
    float want = (float)(row > 0 ? row - 1 : 0) * pitch;
    float content_h = (float)rows * pitch - g->gap_y;
    float max_scroll = content_h - (g->view_bottom - g->top);
    if (max_scroll < 0)
        max_scroll = 0;
    return want < max_scroll ? want : max_scroll;
}

void bs_grid_visible_rows(const bs_grid_layout *g, float scroll, int count, float pad, int *first, int *last)
{
    int rows = (count + g->columns - 1) / g->columns;
    float pitch = bs_grid_row_pitch(g);
    /* Row r covers [top + r*pitch - scroll, ... + card_h]. */
    int f = (int)floorf((scroll - pad - g->card_h - g->top + 1e-3f) / pitch) + 1;
    int l = (int)floorf((BS_CANVAS_H + pad + scroll - g->top) / pitch);
    if (f < 0)
        f = 0;
    if (l > rows - 1)
        l = rows - 1;
    *first = f;
    *last = l;
}
