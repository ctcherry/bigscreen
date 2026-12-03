/*
 * The confirm dialog ("Exit bigscreen?", "Stop watching?", ticket 68): an
 * overlay over the dimmed screen beneath (the renderer dims it). A centred
 * question with two buttons, the focused one ringed in the accent (the
 * ring slides between them). The buttons are 240 wide, wider when a label
 * needs it (both the same). Reads the model's overlay part.
 */
#include <stdlib.h>

#include "core/util.h"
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
#define LABEL_PAD 48.0f /* at least this either side of a label */

typedef struct confirm_paint {
    bool seen;
    bs_tween ring; /* the focused button's index, sliding */
} confirm_paint;

static void *create(void) { return bs_xcalloc(1, sizeof(confirm_paint)); }
static void destroy(void *state) { free(state); }

/* Button `i` (fractional while the ring slides) of width `w`. */
static float button_x(double i, float w) { return BS_CANVAS_W / 2 - w - BTN_GAP / 2 + (float)i * (w + BTN_GAP); }

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    confirm_paint *p = state;
    double i = m->overlay.focus.item < 0 ? 0 : m->overlay.focus.item;
    if (entered || !p->seen) {
        p->seen = true;
        bs_tween_snap(&p->ring, i);
    } else {
        bs_tween_retarget(&p->ring, i, now, BS_FOCUS_SLIDE_MS);
    }
}

static double animations_end(const void *state, double now)
{
    const confirm_paint *p = state;
    return bs_tween_active(&p->ring, now) ? bs_tween_end_ms(&p->ring) : -1;
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    confirm_paint *p = state;
    const bs_model_section *s = bs_model_overlay_find_section(m, BS_SECTION_BUTTONS);
    if (!s)
        return;
    const char *title = m->overlay.title ? m->overlay.title : "";
    float tw = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, 72, title);
    float bw = BTN_W;
    for (size_t i = 0; i < s->item_count; i++) {
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, 40, s->items[i].lines[0] ? s->items[i].lines[0] : "");
        if (lw + 2 * LABEL_PAD > bw)
            bw = lw + 2 * LABEL_PAD;
    }
    /* A flat panel behind the question: this dialog is the Player's "Stop
     * watching?" too, where gradients band in 8-bit PQ (playback_overlay.c). */
    float sw = (tw > 2 * bw + BTN_GAP ? tw : 2 * bw + BTN_GAP) + 2 * 100;
    float top = 440 - 72 - 40, bottom = BTN_Y + BTN_H + 40;
    bs_color scrim = {0, 0, 0, 0.85f};
    bs_gfx_rrect((bs_rect){(BS_CANVAS_W - sw) / 2, top, sw, bottom - top}, 32, scrim, scrim);
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 72, (BS_CANVAS_W - tw) / 2, 440, title, BS_COLOR_TEXT);
    for (size_t i = 0; i < s->item_count; i++) {
        bs_rect r = {button_x((double)i, bw), BTN_Y, bw, BTN_H};
        bs_hit_item(m, s, (int)i, r);
        bs_gfx_rrect(r, 20, (bs_color){0.15f, 0.15f, 0.17f, 1}, (bs_color){0.15f, 0.15f, 0.17f, 1});
        const char *label = s->items[i].lines[0] ? s->items[i].lines[0] : "";
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, 40, label);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, 40, r.x + (r.w - lw) / 2, r.y + BTN_H / 2 + 14, label,
                     BS_COLOR_TEXT);
    }
    if (m->overlay.focus.item >= 0) {
        bs_rect r = {button_x(bs_tween_value(&p->ring, ctx->now_ms), bw) - 5, BTN_Y - 5, bw + 10, BTN_H + 10};
        bs_gfx_ring(r, 25, 4, 0, bs_accent());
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
