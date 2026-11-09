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

bs_rect bs_view_bleed(bs_view v, int fb_w, int fb_h, bs_rect r, float margin)
{
    float x0 = r.x * v.scale + v.off_x, y0 = r.y * v.scale + v.off_y;
    float x1 = (r.x + r.w) * v.scale + v.off_x, y1 = (r.y + r.h) * v.scale + v.off_y;
    if (r.x <= 0 && x0 > -margin)
        x0 = -margin;
    if (r.y <= 0 && y0 > -margin)
        y0 = -margin;
    if (r.x + r.w >= BS_CANVAS_W && x1 < (float)fb_w + margin)
        x1 = (float)fb_w + margin;
    if (r.y + r.h >= BS_CANVAS_H && y1 < (float)fb_h + margin)
        y1 = (float)fb_h + margin;
    return (bs_rect){x0, y0, x1 - x0, y1 - y0};
}

bs_rect bs_cover_rect(float img_w, float img_h, bs_rect dst)
{
    if (!(img_w > 0) || !(img_h > 0) || !(dst.w > 0) || !(dst.h > 0))
        return dst;
    float sx = dst.w / img_w, sy = dst.h / img_h;
    float s = sx > sy ? sx : sy;
    float w = img_w * s, h = img_h * s;
    return (bs_rect){dst.x + (dst.w - w) / 2, dst.y + (dst.h - h) / 2, w, h};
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

/* ---- Card rows (ticket 31) ---- */

float bs_row_slide_for_focus(const bs_row_layout *r, int focus)
{
    return focus <= 1 ? 0 : (float)(focus - 1) * (r->card_w + r->gap);
}

bs_rect bs_row_card(const bs_row_layout *r, int index, float slide)
{
    return (bs_rect){r->left + (float)index * (r->card_w + r->gap) - slide, r->top, r->card_w, r->card_h};
}

bs_rect bs_row_visible(bs_rect r)
{
    float x0 = r.x > BS_ROW_CLIP_LEFT ? r.x : BS_ROW_CLIP_LEFT;
    float x1 = r.x + r.w < BS_CANVAS_W ? r.x + r.w : BS_CANVAS_W;
    return (bs_rect){x0, r.y, x1 - x0, r.h};
}

float bs_row_card_alpha(bs_rect card)
{
    if (!(card.w > 0) || card.x >= BS_CANVAS_W)
        return 0;
    /* Gone while a tenth of the card or less shows, whole from a half. */
    float shown = card.x + card.w - BS_ROW_CLIP_LEFT;
    float a = (shown - card.w * 0.1f) / (card.w * 0.4f);
    return a < 0 ? 0 : a > 1 ? 1 : a;
}
