/*
 * "Exit bigscreen?": an overlay over the dimmed section (the renderer dims
 * it). A centred question with No and Yes buttons, the focused one ringed
 * in amber (the ring slides between them). Reads the model's overlay part.
 */
#include <stdlib.h>

#include "ui/accent.h"
#include "ui/hit.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define BTN_W 240.0f
#define BTN_H 96.0f
#define BTN_GAP 48.0f
#define BTN_Y 520.0f

typedef struct confirm_paint {
    bool seen;
    bs_tween ring_x;
} confirm_paint;

static void *create(void) { return calloc(1, sizeof(confirm_paint)); }
static void destroy(void *state) { free(state); }

static float button_x(int i) { return BS_CANVAS_W / 2 - BTN_W - BTN_GAP / 2 + (float)i * (BTN_W + BTN_GAP); }

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    confirm_paint *p = state;
    double x = button_x(m->overlay.focus.item < 0 ? 0 : m->overlay.focus.item);
    if (entered || !p->seen) {
        p->seen = true;
        bs_tween_snap(&p->ring_x, x);
    } else {
        bs_tween_retarget(&p->ring_x, x, now, BS_FOCUS_SLIDE_MS);
    }
}

static double animations_end(const void *state, double now)
{
    const confirm_paint *p = state;
    return bs_tween_active(&p->ring_x, now) ? bs_tween_end_ms(&p->ring_x) : -1;
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    confirm_paint *p = state;
    const bs_model_section *s = bs_model_overlay_find_section(m, BS_SECTION_BUTTONS);
    if (!s)
        return;
    const char *title = m->overlay.title ? m->overlay.title : "";
    float tw = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, 72, title);
    /* A scrim behind the question, full strength 120 units inside its edge. */
    float sw = (tw > 2 * BTN_W + BTN_GAP ? tw : 2 * BTN_W + BTN_GAP) + 2 * (100 + 120);
    float top = 440 - 72 - 40 - 120, bottom = BTN_Y + BTN_H + 40 + 120;
    bs_gfx_soft_rect((bs_rect){(BS_CANVAS_W - sw) / 2, top, sw, bottom - top}, 240, 120, (bs_color){0, 0, 0, 0.85f});
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 72, (BS_CANVAS_W - tw) / 2, 440, title, BS_COLOR_TEXT);
    for (size_t i = 0; i < s->item_count; i++) {
        bs_rect r = {button_x((int)i), BTN_Y, BTN_W, BTN_H};
        bs_hit_item(m, s, (int)i, r);
        bs_gfx_rrect(r, 20, (bs_color){0.17f, 0.17f, 0.19f, 1}, (bs_color){0.11f, 0.11f, 0.13f, 1});
        const char *label = s->items[i].lines[0] ? s->items[i].lines[0] : "";
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, 40, label);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, 40, r.x + (r.w - lw) / 2, r.y + BTN_H / 2 + 14, label,
                     BS_COLOR_TEXT);
    }
    if (m->overlay.focus.item >= 0) {
        bs_rect r = {(float)bs_tween_value(&p->ring_x, ctx->now_ms) - 5, BTN_Y - 5, BTN_W + 10, BTN_H + 10};
        bs_gfx_ring(r, 25, 4, 10, bs_accent());
    }
}

const bs_painter bs_painter_exit_confirm = {
    .name = "exit_confirm",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
