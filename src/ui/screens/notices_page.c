/*
 * The Notices page: the "Notices" heading where the grids have theirs, then
 * one plain row per Notice (its sentence, up to two lines), the focused row
 * ringed in amber. Rows scroll to keep the focused one in view.
 */
#include <stdlib.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/hit.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/list_scroll.h"
#include "ui/screens/painter.h"

#define ROW_X BS_CONTENT_LEFT /* under the heading, which is where the grids have theirs */
#define ROW_W (BS_CONTENT_RIGHT - BS_CONTENT_LEFT)
#define ROW_H 112.0f
#define ROW_GAP 20.0f
#define ROWS_TOP 220.0f
#define VISIBLE_ROWS 6
#define TEXT_SIZE 34.0f

typedef struct notices_paint {
    int first; /* the first row shown (kept, so hovering a row never moves the list; US-2) */
    int kept;  /* the last row focused: the list stays on it while focus is elsewhere (US-9) */
} notices_paint;

static void *create(void) { return bs_xcalloc(1, sizeof(notices_paint)); }
static void destroy(void *state) { free(state); }

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    notices_paint *p = state;
    const bs_model_section *s = m->section_count ? &m->sections[0] : NULL;
    int count = s ? (int)s->item_count : 0;
    if (entered)
        p->kept = 0;
    bool in_list = m->focus.section == 0 && m->focus.item >= 0 && m->focus.item < count;
    p->kept = bs_list_kept_focus(p->kept, in_list ? m->focus.item : -1, count);
    /* Keys move the window by their rule; the pointer, or focus gone
     * elsewhere (under the Menu), leave it while the row shows. */
    p->first = entered || (in_list && !m->focus_by_pointer) ? bs_list_first_for_focus(p->kept, VISIBLE_ROWS)
                                                            : bs_list_first_for_pointer(p->first, p->kept, count, VISIBLE_ROWS);
}

static double animations_end(const void *state, double now) { return -1; }

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    const notices_paint *p = state;
    bs_grid_layout L = bs_grid_layout_posters(7);
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 64, L.title_x, L.title_baseline, "Notices", BS_COLOR_TEXT);
    const bs_model_section *s = m->section_count ? &m->sections[0] : NULL;
    if (!s)
        return;
    if (!s->item_count) {
        if (s->empty_text)
            bs_text_draw(ctx->text, BS_FONT_REGULAR, 34, L.left, ROWS_TOP + 60, s->empty_text, BS_COLOR_TEXT_DIM);
        return;
    }
    /* The ring only while focus is in the list (not under the Menu). */
    int focus = m->focus.section == 0 ? m->focus.item : -1;
    int first = p->first < (int)s->item_count ? p->first : 0;
    bs_rect ring = {0};
    for (size_t i = (size_t)first; i < s->item_count && i < (size_t)first + VISIBLE_ROWS; i++) {
        bs_rect r = {ROW_X, ROWS_TOP + (float)((int)i - first) * (ROW_H + ROW_GAP), ROW_W, ROW_H};
        bs_hit_item(m, s, (int)i, r);
        bs_gfx_rrect(r, 18, (bs_color){0.14f, 0.14f, 0.16f, 1}, (bs_color){0.10f, 0.10f, 0.12f, 1});
        bs_gfx_rrect((bs_rect){r.x + 30, r.y + ROW_H / 2 - 7, 14, 14}, 7, bs_accent(), bs_accent());
        const char *text = s->items[i].lines[0] ? s->items[i].lines[0] : "";
        float avail = r.w - 74 - 30;
        bool one_line = bs_text_width(ctx->text, BS_FONT_REGULAR, TEXT_SIZE, text) <= avail;
        bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, TEXT_SIZE, r.x + 74, r.y + (one_line ? 68 : 46), avail, 44, 2,
                             BS_ALIGN_LEFT, text, BS_COLOR_TEXT);
        if ((int)i == focus)
            ring = r;
    }
    /* After every row, so the next row doesn't cover its glow (ticket 39). */
    if (focus >= first && focus < first + VISIBLE_ROWS && (size_t)focus < s->item_count)
        bs_gfx_ring(bs_rect_outset(ring, BS_RING_GAP), 18 + BS_RING_GAP, BS_RING_WIDTH, BS_RING_GLOW, bs_accent());
}

const bs_painter bs_painter_notices_page = {
    .name = "notices_page",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
