/*
 * The Movies grid (visual reference A-movies-grid): the "Movies" heading,
 * seven rounded poster cards a row, and the amber focus ring that slides
 * between them. Until the Artwork Pipeline (ticket 05) every card is a title
 * placeholder.
 */
#include <stdio.h>
#include <stdlib.h>

#include "ui/grid_layout.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define CARD_RADIUS 12.0f
#define RING_GAP 5.0f   /* ring sits this far outside the card */
#define RING_WIDTH 4.0f
#define RING_GLOW 10.0f

typedef struct grid_paint {
    bs_grid_layout layout;
    int focus;     /* -1 = none */
    bs_tween ring_x, ring_y; /* content space, top-left of the focused card */
    bs_tween scroll;
} grid_paint;

static void *create(void) { return calloc(1, sizeof(grid_paint)); }
static void destroy(void *state) { free(state); }

static const bs_model_section *the_grid(const bs_screen_model *m, int *focus)
{
    const bs_model_section *g = bs_model_find_section(m, BS_SECTION_GRID);
    *focus = -1;
    if (g && m->focus.section >= 0 && &m->sections[m->focus.section] == g)
        *focus = m->focus.item;
    return g;
}

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    grid_paint *p = state;
    int focus;
    const bs_model_section *g = the_grid(m, &focus);
    p->layout = bs_grid_layout_posters(g && g->columns > 0 ? g->columns : 7);
    int count = g ? (int)g->item_count : 0;
    float scroll = bs_grid_scroll_for_focus(&p->layout, focus, count);
    bs_rect cell = bs_grid_cell(&p->layout, focus < 0 ? 0 : focus);
    bool snap = entered || p->focus < 0 || focus < 0;
    p->focus = focus;
    if (snap) {
        bs_tween_snap(&p->ring_x, cell.x);
        bs_tween_snap(&p->ring_y, cell.y);
        bs_tween_snap(&p->scroll, scroll);
        return;
    }
    bs_tween_retarget(&p->ring_x, cell.x, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->ring_y, cell.y, now, BS_FOCUS_SLIDE_MS);
    bs_tween_retarget(&p->scroll, scroll, now, BS_FOCUS_SLIDE_MS);
}

static double animations_end(const void *state, double now)
{
    const grid_paint *p = state;
    const bs_tween *tw[] = {&p->ring_x, &p->ring_y, &p->scroll};
    double end = -1;
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

static void draw_card(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r)
{
    /* A quiet placeholder: dark rounded card, title near the top as on the
     * reference posters, the year at the foot. */
    bs_gfx_rrect(r, CARD_RADIUS, (bs_color){0.17f, 0.17f, 0.19f, 1}, (bs_color){0.095f, 0.095f, 0.11f, 1});
    float pad = 18;
    if (item->lines[0])
        bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, 27, r.x + pad, r.y + 62, r.w - 2 * pad, 35, 4,
                             BS_ALIGN_CENTER, item->lines[0], BS_COLOR_TEXT);
    if (item->lines[1])
        bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, 22, r.x + pad, r.y + r.h - 26, r.w - 2 * pad, 28, 1,
                             BS_ALIGN_CENTER, item->lines[1], BS_COLOR_TEXT_DIM);
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    grid_paint *p = state;
    const bs_grid_layout *L = &p->layout;
    int focus;
    const bs_model_section *g = the_grid(m, &focus);
    const char *title = g && g->title ? g->title : "Movies";
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 64, L->title_x, L->title_baseline, title, BS_COLOR_TEXT);

    int count = g ? (int)g->item_count : 0;
    if (count == 0) {
        bs_text_draw(ctx->text, BS_FONT_REGULAR, 34, L->left, L->top + 60,
                     "There are no Movies with a file in Radarr yet.", BS_COLOR_TEXT_DIM);
        return;
    }

    /* Cards scroll under the heading, so clip just above the first row
     * (leaving room for the focus glow). */
    float clip_top = L->top - RING_GAP - RING_WIDTH - RING_GLOW * 3;
    bs_gfx_clip(&(bs_rect){0, clip_top, BS_CANVAS_W, BS_CANVAS_H - clip_top});
    float scroll = (float)bs_tween_value(&p->scroll, ctx->now_ms);
    int first, last;
    bs_grid_visible_rows(L, scroll, count, RING_GLOW, &first, &last);
    float alpha = bs_gfx_alpha();
    for (int row = first; row <= last; row++) {
        /* A row scrolling up under the heading fades out rather than
         * leaving a sliver of card below it. */
        float row_bottom = bs_grid_cell(L, row * L->columns).y + L->card_h - scroll;
        float fade = (row_bottom - L->top) / (L->card_h * 0.6f);
        fade = fade < 0 ? 0 : fade > 1 ? 1 : fade;
        if (fade <= 0)
            continue;
        bs_gfx_set_alpha(alpha * fade);
        for (int col = 0; col < L->columns; col++) {
            int i = row * L->columns + col;
            if (i >= count)
                break;
            bs_rect r = bs_grid_cell(L, i);
            r.y -= scroll;
            draw_card(ctx, &g->items[i], r);
        }
    }
    bs_gfx_set_alpha(alpha);
    if (focus >= 0) {
        bs_rect r = {(float)bs_tween_value(&p->ring_x, ctx->now_ms), (float)bs_tween_value(&p->ring_y, ctx->now_ms),
                     L->card_w, L->card_h};
        r.y -= scroll;
        r.x -= RING_GAP;
        r.y -= RING_GAP;
        r.w += 2 * RING_GAP;
        r.h += 2 * RING_GAP;
        bs_gfx_ring(r, CARD_RADIUS + RING_GAP, RING_WIDTH, RING_GLOW, BS_COLOR_AMBER);
    }
    bs_gfx_clip(NULL);
}

const bs_painter bs_painter_movies_grid = {
    .name = "movies_grid",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
