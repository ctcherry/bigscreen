/*
 * The Menu overlay, drawn over the dimmed screen beneath (the renderer
 * dims it): the subject's title, then the entries as a centred column of
 * dark rounded buttons, with the amber ring sliding between them. Reads
 * only the model's overlay part.
 */
#include <stdlib.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/hit.h"
#include "ui/gfx.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define ENTRY_W 620.0f
#define ENTRY_H 84.0f
#define ENTRY_GAP 18.0f
#define RADIUS 18.0f
#define LABEL 36.0f
#define TITLE 52.0f
#define SCRIM_SOFT 120.0f
#define TITLE_GAP 64.0f /* title baseline to the first entry's top */

typedef struct menu_paint {
    bool snap;
    bs_tween ring_y;
} menu_paint;

static void *create(void) { return bs_xcalloc(1, sizeof(menu_paint)); }
static void destroy(void *state) { free(state); }

static const bs_model_section *entries(const bs_screen_model *m)
{
    return bs_model_overlay_find_section(m, BS_SECTION_BUTTONS);
}

/* The first entry's top, centring title and entries on the canvas. */
static float first_top(size_t count)
{
    float h = TITLE_GAP + (float)count * ENTRY_H + (float)(count ? count - 1 : 0) * ENTRY_GAP;
    return (BS_CANVAS_H - h) / 2 + TITLE_GAP;
}

static float entry_y(size_t count, int i) { return first_top(count) + (float)i * (ENTRY_H + ENTRY_GAP); }

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    menu_paint *p = state;
    const bs_model_section *s = entries(m);
    size_t count = s ? s->item_count : 0;
    double y = entry_y(count, m->overlay.focus.item < 0 ? 0 : m->overlay.focus.item);
    if (entered)
        bs_tween_snap(&p->ring_y, y);
    else
        bs_tween_retarget(&p->ring_y, y, now, BS_FOCUS_SLIDE_MS);
}

static double animations_end(const void *state, double now)
{
    const menu_paint *p = state;
    return bs_tween_active(&p->ring_y, now) ? bs_tween_end_ms(&p->ring_y) : -1;
}

/* The soft scrim behind the title and entries; the renderer darkens the
 * screen beneath with it (painter.h). It reaches full strength SCRIM_SOFT
 * inside its edge. */
static bool scrim(const bs_screen_model *m, bs_rect *rect, float *radius, float *soft, float *alpha)
{
    const bs_model_section *s = entries(m);
    size_t count = s ? s->item_count : 0;
    float x = (BS_CANVAS_W - ENTRY_W) / 2;
    float top = first_top(count);
    float bottom = entry_y(count, (int)count) - ENTRY_GAP;
    float title_top = top - TITLE_GAP - 50;
    *rect = (bs_rect){x - 160 - SCRIM_SOFT, title_top - SCRIM_SOFT, ENTRY_W + 2 * (160 + SCRIM_SOFT),
                      bottom - title_top + 2 * SCRIM_SOFT};
    *radius = SCRIM_SOFT * 2;
    *soft = SCRIM_SOFT;
    *alpha = 0.85f;
    return true;
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    menu_paint *p = state;
    const bs_model_section *s = entries(m);
    size_t count = s ? s->item_count : 0;
    float x = (BS_CANVAS_W - ENTRY_W) / 2;
    float top = first_top(count);
    if (m->overlay.title) {
        bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, TITLE, x - 200, top - TITLE_GAP + 4, ENTRY_W + 400, 60, 1,
                             BS_ALIGN_CENTER, m->overlay.title, BS_COLOR_TEXT);
    }
    for (size_t i = 0; i < count; i++) {
        bs_rect r = {x, entry_y(count, (int)i), ENTRY_W, ENTRY_H};
        bs_hit_item(m, s, (int)i, r);
        bs_gfx_rrect(r, RADIUS, (bs_color){0.17f, 0.17f, 0.19f, 1}, (bs_color){0.11f, 0.11f, 0.13f, 1});
        const char *label = s->items[i].lines[0] ? s->items[i].lines[0] : "";
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, LABEL, label);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, LABEL, r.x + (r.w - lw) / 2, r.y + ENTRY_H / 2 + 13, label,
                     BS_COLOR_TEXT);
    }
    if (count && m->overlay.focus.item >= 0) {
        bs_rect r = {x - 5, (float)bs_tween_value(&p->ring_y, ctx->now_ms) - 5, ENTRY_W + 10, ENTRY_H + 10};
        bs_gfx_ring(r, RADIUS + 5, 4, 10, bs_accent());
    }
}

const bs_painter bs_painter_menu = {
    .name = "menu",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
    .scrim = scrim,
};
