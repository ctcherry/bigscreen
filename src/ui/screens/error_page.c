/*
 * The Error page (direction A: near-black, quiet). The first problem is the
 * sentence, large; any others follow smaller beneath it. Then Try again and
 * Quit, the focused one ringed in amber. No rail, no icons, no animation:
 * it must be readable across the room and nothing else.
 */
#include <stdio.h>
#include <stdlib.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/hit.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/page_layout.h"
#include "ui/screens/painter.h"

#define TEXT_X BS_CONTENT_LEFT /* where every page's content starts (ticket 29) */
#define TEXT_W (BS_CONTENT_RIGHT - BS_CONTENT_LEFT)
#define LEAD_SIZE 56.0f
#define LEAD_LINE 74.0f
#define MORE_SIZE 34.0f
#define MORE_LINE 46.0f
#define MORE_SHOWN 4
#define BTN_W 320.0f
#define BTN_H 100.0f
#define BTN_GAP 40.0f
#define BTN_Y 820.0f
#define LEAD_LINES 5
#define MORE_LINES 3

/* The other problems' text budget (US-19): none reaches the buttons or
 * their ring, so a longer lead leaves room for fewer of them. */
static const bs_error_text_layout MORE = {
    .line_h = MORE_LINE,
    .gap = 14,
    .descent = MORE_SIZE * 0.3f,
    .bottom = BTN_Y - BS_FOCUS_REACH,
    .max_lines = MORE_LINES,
};

static void *create(void) { return bs_xcalloc(1, 1); }
static void destroy(void *state) { free(state); }
static void update(void *state, const bs_screen_model *m, double now, bool entered) {}
static double animations_end(const void *state, double now) { return -1; }

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    const bs_model_section *text = bs_model_find_section(m, BS_SECTION_ROW);
    float y = 250;
    if (text) {
        for (size_t i = 0; i < text->item_count; i++) {
            const char *s = text->items[i].lines[0] ? text->items[i].lines[0] : "";
            if (i == 0) {
                int lines = bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, LEAD_SIZE, TEXT_X, y, TEXT_W, LEAD_LINE,
                                                 LEAD_LINES, BS_ALIGN_LEFT, s, BS_COLOR_TEXT);
                y += (float)lines * LEAD_LINE + 24;
                continue;
            }
            if (i > MORE_SHOWN || !bs_error_problem_fits(&MORE, y, i + 1 < text->item_count)) {
                char more[48];
                snprintf(more, sizeof more, "…and %zu more", text->item_count - i);
                bs_text_draw(ctx->text, BS_FONT_REGULAR, MORE_SIZE, TEXT_X, y, more, BS_COLOR_TEXT_DIM);
                break;
            }
            int lines = bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, MORE_SIZE, TEXT_X, y, TEXT_W, MORE_LINE,
                                             MORE_LINES, BS_ALIGN_LEFT, s, BS_COLOR_TEXT_DIM);
            y = bs_error_after(&MORE, y, lines);
        }
    }
    const bs_model_section *buttons = bs_model_find_section(m, BS_SECTION_BUTTONS);
    if (!buttons)
        return;
    for (size_t i = 0; i < buttons->item_count; i++) {
        bs_rect r = {TEXT_X + (float)i * (BTN_W + BTN_GAP), BTN_Y, BTN_W, BTN_H};
        bs_hit_item(m, buttons, (int)i, r);
        bs_gfx_rrect(r, 22, (bs_color){0.17f, 0.17f, 0.19f, 1}, (bs_color){0.11f, 0.11f, 0.13f, 1});
        const char *label = buttons->items[i].lines[0] ? buttons->items[i].lines[0] : "";
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, 42, label);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, 42, r.x + (r.w - lw) / 2, r.y + BTN_H / 2 + 15, label, BS_COLOR_TEXT);
        if (m->focus.section >= 0 && m->focus.item == (int)i)
            bs_gfx_ring((bs_rect){r.x - 5, r.y - 5, r.w + 10, r.h + 10}, 27, 4, 10, bs_accent());
    }
}

const bs_painter bs_painter_error_page = {
    .name = "error_page",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};

/* "Getting your library…" (core/screens/library_wait.h) is drawn the same
 * way: the sentence and its quieter line, and in its failed variant the
 * reasons and the two buttons. */
const bs_painter bs_painter_library_wait = {
    .name = "library_wait",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
